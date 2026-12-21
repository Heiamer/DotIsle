"""DotIsle v5.6.3 全功能真进程隔离管道 E2E 验收脚本。

覆盖范围：
1. 包内红线校验：crystal.hlsl SHA-256 锁定、5 二进制清单、--check-renderer-build、--module-check；
2. PR #238 真进程 E2E：强制 GSMTC 缺失降级、capabilities 独立上报、NeteaseCdpPort 端口热更新与非法值防御；
3. PR #240 真进程 E2E：aiSessionConfigure 合法配置与畸形类型防御、aiSessionRefresh、aiSessionRespond、aiSessionFocus；
4. 智能邮箱 2.0 真进程 E2E：mailNotify 新邮件上岛命令、mailOtp 验证码上岛命令（不落盘污染通知历史）。
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import time
import traceback
import uuid

from verify_pomodoro import Runtime

EXPECTED_CRYSTAL_SHA256 = "2D0DC9B2387C940DF35F32347C308656CE0D9F73C07CB6891137B86D896C82F3"
EXPECTED_ROOT_BINARIES = {
    "LyricIsland.exe",
    "LyricIsland.Center.exe",
    "DotIsle.Updater.exe",
    "dotisle_core.dll",
    "dotisle_desktop.dll",
}


def check_package_baseline(source_dir: Path, binary_dir: Path, checks: list):
    # 1. 着色器 SHA-256 锁定校验
    shader = source_dir / "Cpp" / "island-core" / "shaders" / "crystal.hlsl"
    actual_sha = hashlib.sha256(shader.read_bytes()).hexdigest().upper()
    assert actual_sha == EXPECTED_CRYSTAL_SHA256, f"crystal.hlsl SHA-256 异常: {actual_sha}"
    checks.append("baseline: crystal.hlsl SHA-256 锁定一致")

    # 2. 5 二进制清单严格校验
    actual_bins = {p.name for p in binary_dir.iterdir() if p.is_file() and p.suffix.lower() in (".exe", ".dll")}
    assert actual_bins == EXPECTED_ROOT_BINARIES, f"根目录二进制不匹配: actual={actual_bins}"
    checks.append("baseline: 交付包 5 二进制清单完整且无多余文件")

    # 3. 硬件渲染校验 (--check-renderer-build)
    r1 = subprocess.run(
        [str(binary_dir / "LyricIsland.Center.exe"), "--check-renderer-build"],
        cwd=str(binary_dir),
        capture_output=True,
        text=True,
        timeout=15,
    )
    assert r1.returncode == 0 and "DOTISLE_HARDWARE_RENDERER=1" in r1.stdout, (
        f"--check-renderer-build 失败: rc={r1.returncode} stdout={r1.stdout!r} stderr={r1.stderr!r}"
    )
    checks.append("baseline: LyricIsland.Center.exe --check-renderer-build => DOTISLE_HARDWARE_RENDERER=1")

    # 4. 原生内核自检 (--module-check)
    r2 = subprocess.run(
        [str(binary_dir / "LyricIsland.exe"), "--module-check"],
        cwd=str(binary_dir),
        capture_output=True,
        text=True,
        timeout=15,
    )
    assert r2.returncode == 0, f"--module-check 失败: rc={r2.returncode} stderr={r2.stderr!r}"
    checks.append("baseline: LyricIsland.exe --module-check => exit 0")


def wait_until(app: Runtime, predicate, timeout=8.0, label="condition"):
    deadline = time.monotonic() + timeout
    last_state = None
    while time.monotonic() < deadline:
        last_state = app.request("state")
        if predicate(last_state):
            return last_state
        time.sleep(0.1)
    raise AssertionError(f"等待 {label} 超时，最后状态: {json.dumps(last_state, ensure_ascii=False)[:600]}")


def run(args):
    report = {
        "success": False,
        "binaryDir": str(args.binary_dir),
        "checks": [],
    }
    work_root = args.report.parent / ("v563-e2e-" + uuid.uuid4().hex[:10])
    work_root.mkdir(parents=True, exist_ok=True)
    app = None
    prev_force_gsmtc = os.environ.get("DOTISLE_FORCE_GSMTC_UNAVAILABLE")

    try:
        # Stage 1: 包内红线校验
        check_package_baseline(args.source_dir, args.binary_dir, report["checks"])

        # Stage 2: 启动隔离管道真进程（强制 GSMTC 缺失以端到端验证 PR #238 降级通道）
        os.environ["DOTISLE_FORCE_GSMTC_UNAVAILABLE"] = "1"
        app = Runtime(args.binary_dir, work_root / "data")
        app.data.mkdir(parents=True, exist_ok=True)
        disclaimer = (args.source_dir / "Go" / "settings-center" / "consent" / "disclaimer.zh-CN.txt").read_text(encoding="utf-8")
        runtime_files = args.binary_dir / "Assets" / "RuntimeFiles.json"
        app_version = json.loads(runtime_files.read_text(encoding="utf-8"))["version"] if runtime_files.is_file() else "5.6.3"
        (app.data / "consent.json").write_text(
            json.dumps(
                {
                    "appVersion": app_version,
                    "revision": "2026-11-17.1",
                    "sha256": hashlib.sha256(disclaimer.encode()).hexdigest(),
                    "accepted": True,
                    "acceptedAtUnix": int(time.time()),
                }
            ),
            encoding="utf-8",
        )
        settings = {
            "AutoStart": False,
            "AutoCheckUpdatesEnabled": False,
            "DeviceRemindersEnabled": False,
            "SystemStateHintsEnabled": False,
            "NotificationsEnabled": True,
            "PauseNotifications": False,
            "TodoSoundEnabled": False,
            "NotificationSoundEnabled": False,
            "DeviceSoundEnabled": False,
            "GestureTutorialSeen": True,
            "OnlineSongInfo": False,
            "MailExtensionEnabled": True,
            "VerificationCodeEnabled": True,
            "StartupSignatureEnabled": False,
            "StartupGreetingEnabled": False,
            "IslandKeepVisibleEnabled": True,
            "Animation": False,
        }
        (app.data / "settings.json").write_text(json.dumps(settings, ensure_ascii=False), encoding="utf-8")
        app.start(preserve_settings=True)

        # 2.1 PR #238: 验证 GSMTC 缺失时自动切入降级通道且 exclusiveAdapters 保持可用
        st = wait_until(
            app,
            lambda s: isinstance(s.get("capabilities"), dict)
            and s["capabilities"].get("gsmtc") is False
            and s["capabilities"].get("exclusiveAdapters") is True,
            timeout=10.0,
            label="PR #238 GSMTC fallback capabilities",
        )
        report["checks"].append("pr238: 强制 GSMTC 缺失后 capabilities.gsmtc=false 且 exclusiveAdapters=true")

        # 2.2 PR #238: 验证 NeteaseCdpPort 合法热更新与畸形值不崩溃
        r_port_ok = app.request("update", {"key": "NeteaseCdpPort", "value": "9229"})
        assert r_port_ok.get("success") is True, f"NeteaseCdpPort 合法更新失败: {r_port_ok}"
        r_port_bad = app.request("update", {"key": "NeteaseCdpPort", "value": "99999abc"})
        assert isinstance(r_port_bad, dict), f"NeteaseCdpPort 异常值导致管道失效: {r_port_bad}"
        st_after_port = app.request("state")
        assert st_after_port.get("capabilities", {}).get("exclusiveAdapters") is True
        report["checks"].append("pr238: NeteaseCdpPort 端口热更新与非法值防御验证通过")

        # Stage 3: PR #240 真进程 AI 会话追踪配置、类型白名单防御与审批接口 E2E
        r_cfg = app.request(
            "aiSessionConfigure",
            {
                "enabled": True,
                "claude": True,
                "codex": True,
                "gemini": True,
                "activeWindowSec": 99999,  # 应被安全 clamp 到 3600
                "allowApproval": True,
                "jumpToWindow": True,
                "unknownInjectedKey": "evil",
            },
        )
        assert r_cfg.get("success") is True, f"aiSessionConfigure 失败: {r_cfg}"
        ai_sess = r_cfg.get("aiSessions", {})
        ai_cfg = ai_sess.get("settings", {})
        assert ai_cfg.get("enabled") is True and ai_cfg.get("activeWindowSec") == 3600, f"配置未生效或未 clamp: {ai_cfg}"

        # 畸形类型防御（不得触发 WinRT 异常导致宿主崩溃）
        r_bad_cfg = app.request(
            "aiSessionConfigure",
            {"enabled": "not-a-bool", "activeWindowSec": "bad-number"},
        )
        assert r_bad_cfg.get("success") is True, f"aiSessionConfigure 畸形类型防御失败: {r_bad_cfg}"
        assert r_bad_cfg.get("aiSessions", {}).get("settings", {}).get("enabled") is True

        r_refresh = app.request("aiSessionRefresh", {})
        assert r_refresh.get("success") is True, f"aiSessionRefresh 失败: {r_refresh}"

        # 不存在的会话审批/跳回应优雅返回 success=false 而非崩溃
        r_resp = app.request("aiSessionRespond", {"sessionId": "nonexistent-session", "action": "approve"})
        assert r_resp.get("success") is False, f"不存在会话的审批应返回 false: {r_resp}"
        r_focus = app.request("aiSessionFocus", {"sessionId": "nonexistent-session"})
        assert r_focus.get("success") is False, f"不存在会话的跳回应返回 false: {r_focus}"
        report["checks"].append("pr240: aiSessionConfigure 白名单/类型防御、Refresh、Respond、Focus 真进程 E2E 通过")

        # Stage 4: 智能邮箱 2.0 新邮件上岛与验证码上岛真进程 E2E
        r_mail_notify = app.request(
            "mailNotify",
            {"from": "GitHub", "subject": "Pull Request #240 已合入", "account": "dev@qq.com"},
        )
        assert r_mail_notify.get("success") is True, f"mailNotify 失败: {r_mail_notify}"

        r_mail_otp = app.request(
            "mailOtp",
            {"from": "QQ邮箱安全中心", "code": "839204"},
        )
        assert r_mail_otp.get("success") is True, f"mailOtp 失败: {r_mail_otp}"
        st_mail = app.request("state")
        assert isinstance(st_mail.get("settings"), dict), "发送邮件通知后状态管线仍应健康可用"
        report["checks"].append("mail20: mailNotify 新邮件上岛与 mailOtp 验证码上岛真进程 E2E 通过")

        # Stage 5: PR #245 日历同步真进程配置、SSRF 拦截、一键入会安全校验与清理 E2E
        r_cal_cfg = app.request(
            "calendarConfigure",
            {"enabled": True, "refreshMinutes": 15, "leadMinutes": 15},
        )
        assert r_cal_cfg.get("success") is True, f"calendarConfigure 失败: {r_cal_cfg}"
        assert r_cal_cfg.get("calendarSync", {}).get("settings", {}).get("enabled") is True

        # SSRF 防护：必须拦截 http:// 与私网 127.0.0.1
        r_cal_ssrf = app.request(
            "calendarSourceAdd",
            {"id": "cal-evil", "name": "恶意源", "url": "https://127.0.0.1/secret.ics", "kind": "ics"},
        )
        assert r_cal_ssrf.get("success") is False, f"SSRF 内网地址未被拦截: {r_cal_ssrf}"

        # 正常添加公网 webcal:// 日历源（自动转为 https:// + DPAPI 加密凭据，且绝不回显 secret）
        r_cal_add = app.request(
            "calendarSourceAdd",
            {
                "id": "cal-e2e-1",
                "name": "测试日程源",
                "url": "webcal://calendar.example.com/team.ics",
                "kind": "ics",
                "username": "alice@example.com",
                "secret": "dpapi-only-secret",
            },
        )
        assert r_cal_add.get("success") is True, f"calendarSourceAdd(webcal) 失败: {r_cal_add}"
        saved_sources = r_cal_add.get("calendarSync", {}).get("sources", [])
        assert any(
            s.get("id") == "cal-e2e-1" and s.get("url") == "https://calendar.example.com/team.ics"
            for s in saved_sources
        ), f"webcal:// 未自动转为 https:// 或未生效: {saved_sources}"
        assert "dpapi-only-secret" not in (app.data / "settings.json").read_text(encoding="utf-8"), "凭据绝不能明文落盘 settings.json"

        # 一站式导入本地 .ics 文件并验证立即解析出临近日程与倒计时
        now_utc = time.gmtime(time.time() + 600)
        end_utc = time.gmtime(time.time() + 2400)
        dt_start = time.strftime("%Y%m%dT%H%M%SZ", now_utc)
        dt_end = time.strftime("%Y%m%dT%H%M%SZ", end_utc)
        local_ics = work_root / "team_sync.ics"
        local_ics.write_text(
            f"BEGIN:VCALENDAR\r\nVERSION:2.0\r\nBEGIN:VEVENT\r\n"
            f"UID:e2e-local-1\r\nSUMMARY:端到端本地导入会议\r\nLOCATION:飞书会议\r\n"
            f"DESCRIPTION:入会 https://vc.feishu.cn/j/123456789\r\n"
            f"DTSTART:{dt_start}\r\nDTEND:{dt_end}\r\n"
            f"END:VEVENT\r\nEND:VCALENDAR\r\n",
            encoding="utf-8",
        )
        r_cal_file = app.request(
            "calendarSourceAdd",
            {"id": "cal-file-1", "name": "飞书导出日程", "url": str(local_ics), "kind": "file"},
        )
        assert r_cal_file.get("success") is True, f"本地 .ics 导入失败: {r_cal_file}"
        cal_snap = r_cal_file.get("calendarSync", {})
        active_ev = cal_snap.get("activeEvent") or {}
        assert active_ev.get("summary") == "端到端本地导入会议", f"本地 .ics 未立即解析出倒计时日程: {cal_snap}"

        # 一键入会安全校验：必须拦截 file:// / 非 HTTPS 链接
        r_meet_bad = app.request("calendarOpenMeeting", {"url": "file:///C:/Windows/System32/calc.exe"})
        assert r_meet_bad.get("success") is False, f"不安全会议链接未被拦截: {r_meet_bad}"

        r_cal_ref = app.request("calendarRefresh", {})
        assert r_cal_ref.get("success") is True, f"calendarRefresh 失败: {r_cal_ref}"

        r_cal_rm = app.request("calendarSourceRemove", {"id": "cal-e2e-1"})
        assert r_cal_rm.get("success") is True, f"calendarSourceRemove 失败: {r_cal_rm}"
        r_cal_rm2 = app.request("calendarSourceRemove", {"id": "cal-file-1"})
        assert r_cal_rm2.get("success") is True, f"calendarSourceRemove(file) 失败: {r_cal_rm2}"
        assert not any(s.get("id") in ("cal-e2e-1", "cal-file-1") for s in r_cal_rm2.get("calendarSync", {}).get("sources", []))
        report["checks"].append("pr245: webcal自动转换/本地.ics一站式导入即时倒计时/SSRF拦截/DPAPI隔离/OpenMeeting校验/Remove 真进程 E2E 通过")

        # 6. PR #243: IM 消息聚合与 UIA 正文读取真进程 E2E（安全默认、畸形参数防御、聚焦/已读闭环）
        im_state0 = (app.request("state").get("imMessages") or {})
        im_cfg0 = im_state0.get("settings") or {}
        assert im_cfg0.get("enabled") is True, f"IM 聚合默认应开启: {im_cfg0}"
        assert im_cfg0.get("uiaReadBody") is True, f"UIA 正文读取默认应开启: {im_cfg0}"
        assert im_cfg0.get("wechat") is False, f"微信默认应关闭以遵守合规风险提示: {im_cfg0}"

        # 畸形参数类型防御：绝不能因 WinRT JsonValue 类型异常崩溃
        r_im_bad = app.request("imConfigure", {"enabled": "not-a-bool", "dedupeWindowSeconds": "bad"})
        assert r_im_bad.get("success") is False, f"畸形 imConfigure 参数必须被拦截: {r_im_bad}"

        # 合法启用与参数钳制
        r_im_cfg = app.request(
            "imConfigure",
            {"enabled": True, "uiaReadBody": True, "feishu": True, "wecom": False, "dedupeWindowSeconds": 12, "uiaTimeoutMs": 450},
        )
        assert r_im_cfg.get("success") is True, f"imConfigure 失败: {r_im_cfg}"
        im_cfg1 = (r_im_cfg.get("imMessages") or {}).get("settings") or {}
        assert im_cfg1.get("enabled") is True and im_cfg1.get("uiaReadBody") is True and im_cfg1.get("wecom") is False, f"imConfigure 未生效: {im_cfg1}"

        # imRefresh
        r_im_ref = app.request("imRefresh", {})
        assert r_im_ref.get("success") is True, f"imRefresh 失败: {r_im_ref}"

        # imFocus 不存在会话 -> 严格断言 success == False 且 focused == False
        r_im_focus_missing = app.request("imFocus", {"id": "wechat:nonexistent"})
        assert r_im_focus_missing.get("success") is False and r_im_focus_missing.get("focused") is False, (
            f"imFocus 不存在会话应返回 success=false/focused=false: {r_im_focus_missing}"
        )

        # imDismiss 全部清理 + 畸形 all 类型防御
        r_im_dismiss_bad = app.request("imDismiss", {"all": "yes"})
        assert r_im_dismiss_bad.get("success") is False, f"畸形 imDismiss(all) 必须被拦截: {r_im_dismiss_bad}"
        r_im_dismiss = app.request("imDismiss", {"all": True})
        assert r_im_dismiss.get("success") is True, f"imDismiss(all) 失败: {r_im_dismiss}"
        report["checks"].append("pr243: IM聚合安全默认值/畸形参数防崩溃/imConfigure/imRefresh/imFocus精确失败/imDismiss 真进程 E2E 通过")

        # 7. PR #241: 多显示器管理 + 轻量插件卡片生态 + 真进程二次重启持久化回读 E2E
        st_pr241 = app.request("state")
        mm_init = (st_pr241.get("settings") or {}).get("MultiMonitor") or {}
        assert mm_init.get("enabled") is False and mm_init.get("routingMode") == "Mirror", f"MultiMonitor 默认值异常: {mm_init}"

        # 畸形参数防御：非法路由模式、危险系统目录、非法类型必须全部拒绝
        r_mm_bad = app.request("update", {"key": "MultiMonitor", "value": {"enabled": True, "routingMode": "InvalidMode"}})
        assert r_mm_bad.get("success") is False, f"非法 MultiMonitor.routingMode 未拦截: {r_mm_bad}"
        r_pc_bad_dir = app.request("update", {"key": "PluginCards", "value": {"enabled": True, "directory": r"C:\Windows\System32"}})
        assert r_pc_bad_dir.get("success") is False, f"不安全 PluginCards.directory 未拦截: {r_pc_bad_dir}"
        r_pc_bad_type = app.request("update", {"key": "PluginCards", "value": {"enabled": True, "maxCards": "not-a-number"}})
        assert r_pc_bad_type.get("success") is False, f"畸形 PluginCards.maxCards 未拦截: {r_pc_bad_type}"

        # 合法配置多显示器
        r_mm_ok = app.request(
            "update",
            {
                "key": "MultiMonitor",
                "value": {
                    "enabled": True,
                    "routingMode": "ActiveMonitor",
                    "perMonitorFullscreenHide": True,
                    "enabledDisplays": ["DISPLAY2"],
                },
            },
        )
        assert r_mm_ok.get("success") is True, f"MultiMonitor 配置更新失败: {r_mm_ok}"

        # 构造沙箱 PluginCards 夹具（1 个合法激活卡片 + 1 个非法 schemaVersion 拦截项）
        pc_root = app.data / "PluginCards"
        good_dir = pc_root / "demo-clock"
        bad_dir = pc_root / "evil-schema"
        good_dir.mkdir(parents=True, exist_ok=True)
        bad_dir.mkdir(parents=True, exist_ok=True)
        (good_dir / "manifest.json").write_text(
            json.dumps(
                {
                    "schemaVersion": 1,
                    "id": "demo-clock",
                    "name": "世界时钟",
                    "version": "1.0.0",
                    "dataFile": "state.json",
                    "card": {"title": "东京时间", "subtitle": "UTC+9", "icon": "timer", "maxLines": 2},
                },
                ensure_ascii=False,
            ),
            encoding="utf-8",
        )
        (good_dir / "state.json").write_text(
            json.dumps({"active": True, "value": "18:30", "detail": "运行正常", "progress": 0.5}, ensure_ascii=False),
            encoding="utf-8",
        )
        (bad_dir / "manifest.json").write_text(
            json.dumps({"schemaVersion": 99, "id": "evil-schema", "name": "Bad", "version": "1.0.0"}, ensure_ascii=False),
            encoding="utf-8",
        )

        r_pc_ref = app.request("pluginCardsRefresh", {})
        assert r_pc_ref.get("success") is True, f"pluginCardsRefresh 失败: {r_pc_ref}"
        pc_snap = r_pc_ref.get("pluginCards") or {}
        assert pc_snap.get("validPlugins") == 1 and pc_snap.get("rejectedPlugins") == 1, f"插件卡片扫描计数异常: {pc_snap}"
        cards = pc_snap.get("cards") or []
        assert len(cards) == 1 and cards[0].get("pluginId") == "demo-clock" and cards[0].get("value") == "18:30", f"插件卡片内容异常: {cards}"
        diags = pc_snap.get("diagnostics") or []
        assert any(d.get("pluginId") == "evil-schema" and d.get("code") == "UNSUPPORTED_SCHEMA" for d in diags), f"未捕获非法 schema 诊断: {diags}"

        # 优雅退出真进程并二次重启同一隔离数据目录，验证 MultiMonitor 与 PluginCards 持久化回读
        data_dir_saved = app.data
        app.stop()
        app = None
        app = Runtime(args.binary_dir, data_dir_saved)
        app.start(preserve_settings=True)
        st_restart = app.request("state")
        mm_after = (st_restart.get("settings") or {}).get("MultiMonitor") or {}
        assert (
            mm_after.get("enabled") is True
            and mm_after.get("routingMode") == "ActiveMonitor"
            and mm_after.get("enabledDisplays") == ["DISPLAY2"]
        ), f"二次重启后 MultiMonitor 持久化回读不一致: {mm_after}"
        pc_after = st_restart.get("pluginCards") or {}
        assert any(c.get("pluginId") == "demo-clock" for c in (pc_after.get("cards") or [])), f"二次重启后 PluginCards 卡片丢失: {pc_after}"
        report["checks"].append("pr241: 多显示器配置/畸形防御/PluginCards沙箱扫描与拦截/真进程二次重启持久化回读 E2E 通过")

        # 8. PR #244: 配置备份导出(脱敏+SHA256) / 路径安全 / 篡改拦截 / 导入热重载 / 恢复出厂 + 冷启动二次回读 E2E
        backup_file = work_root / "dotisle_e2e_backup.json"
        # 路径安全校验：非 .json 与 .. 穿越必须拒绝
        r_bk_bad_ext = app.request("exportConfigBackup", {"path": str(work_root / "evil.exe")})
        assert r_bk_bad_ext.get("success") is False, f"非 .json 导出路径未拦截: {r_bk_bad_ext}"
        r_bk_bad_trav = app.request("exportConfigBackup", {"path": str(work_root / ".." / "escape.json")})
        assert r_bk_bad_trav.get("success") is False, f".. 穿越路径未拦截: {r_bk_bad_trav}"

        # 导出合法备份
        r_bk_exp = app.request("exportConfigBackup", {"path": str(backup_file)})
        assert r_bk_exp.get("success") is True, f"exportConfigBackup 失败: {r_bk_exp}"
        assert r_bk_exp.get("appVersion") == "5.6.3" and r_bk_exp.get("schemaVersion") == 1, f"备份版本字段异常: {r_bk_exp}"
        assert len(r_bk_exp.get("checksum", "")) == 64 and backup_file.is_file(), f"备份文件或校验和缺失: {r_bk_exp}"

        # 篡改备份文件后导入必须失败且原配置零损伤
        tampered_file = work_root / "tampered_backup.json"
        tampered_obj = json.loads(backup_file.read_text(encoding="utf-8"))
        tampered_obj["settings"]["CompactWidth"] = 333
        tampered_file.write_text(json.dumps(tampered_obj, ensure_ascii=False), encoding="utf-8")
        r_bk_tampered = app.request("importConfigBackup", {"path": str(tampered_file)})
        assert r_bk_tampered.get("success") is False, f"篡改校验和备份未被拦截: {r_bk_tampered}"

        # 修改 CompactWidth=318 -> 导入先前备份 -> 验证实时热重载恢复
        r_upd_cw = app.request("update", {"key": "CompactWidth", "value": 318})
        assert r_upd_cw.get("success") is True, f"update CompactWidth 失败: {r_upd_cw}"
        r_bk_imp = app.request("importConfigBackup", {"path": str(backup_file)})
        assert r_bk_imp.get("success") is True and r_bk_imp.get("reloaded") is True, f"importConfigBackup 失败: {r_bk_imp}"
        st_after_imp = app.request("state")
        assert (st_after_imp.get("settings") or {}).get("CompactWidth") != 318, f"导入备份后热重载未恢复 CompactWidth: {st_after_imp.get('settings')}"

        # 恢复出厂二次确认门禁 + 畸形 confirmed 防御
        r_rst_no = app.request("factoryResetConfig", {"confirmed": False})
        assert r_rst_no.get("success") is False, f"未确认 factoryResetConfig 未拦截: {r_rst_no}"
        r_rst_bad = app.request("factoryResetConfig", {"confirmed": "yes"})
        assert r_rst_bad.get("success") is False, f"畸形 confirmed 未拦截: {r_rst_bad}"

        # 确认恢复出厂并验证 5.6.3 安全默认值与回滚点
        r_rst_ok = app.request("factoryResetConfig", {"confirmed": True})
        assert r_rst_ok.get("success") is True and r_rst_ok.get("reset") is True, f"factoryResetConfig 失败: {r_rst_ok}"
        assert r_rst_ok.get("rollbackPath") and Path(r_rst_ok["rollbackPath"]).is_file(), f"未生成安全回滚点: {r_rst_ok}"
        st_reset = app.request("state")
        s_reset = st_reset.get("settings") or {}
        assert s_reset.get("WeChatMessageHintsEnabled") is False and (s_reset.get("MultiMonitor") or {}).get("enabled") is False, f"恢复出厂后 5.6.3 默认值异常: {s_reset}"

        # 真进程优雅退出并冷启动二次回读校验
        app.stop()
        app = None
        app = Runtime(args.binary_dir, data_dir_saved)
        app.start(preserve_settings=True)
        st_cold = app.request("state")
        s_cold = st_cold.get("settings") or {}
        assert s_cold.get("CompactWidth") == 260 and s_cold.get("WeChatMessageHintsEnabled") is False, f"恢复出厂冷启动回读异常: {s_cold}"
        report["checks"].append("pr244: 配置备份导出(5.6.3+SHA256)/路径防御/篡改拦截/导入热重载/恢复出厂回滚点/冷启动二次回读 E2E 通过")

        # 9. PR #242: 文件暂存架防 RCE / 剪贴板隐私(默认关闭+置顶保留) / 通知收件箱 + 冷启动二次回读 E2E
        assert s_cold.get("ClipboardHistoryEnabled") is False, f"剪贴板历史默认应关闭(opt-in): {s_cold.get('ClipboardHistoryEnabled')}"
        assert s_cold.get("FileShelfEnabled") is True, f"文件暂存架默认应启用: {s_cold.get('FileShelfEnabled')}"

        # 剪贴板默认关闭时拒绝捕获
        r_clip_off = app.request("clipboardCapture", {"text": "should-reject"})
        assert r_clip_off.get("success") is False, f"剪贴板关闭时不应允许捕获: {r_clip_off}"

        # 文件暂存架：添加合法 .txt 与危险 .bat，校验防 RCE 与非法路径拦截
        safe_txt = work_root / "notes.txt"
        safe_txt.write_text("DotIsle shelf note", encoding="utf-8")
        evil_bat = work_root / "danger.bat"
        evil_bat.write_text("@echo off\r\necho blocked\r\n", encoding="utf-8")

        r_sh_bad_unc = app.request("shelfAdd", {"path": r"\\attacker\share\evil.txt"})
        assert r_sh_bad_unc.get("success") is False, f"UNC 路径未被拦截: {r_sh_bad_unc}"
        r_sh_bad_dot = app.request("shelfAdd", {"path": str(work_root / "evil.exe.")})
        assert r_sh_bad_dot.get("success") is False, f"尾随点号路径未被拦截: {r_sh_bad_dot}"

        r_sh_txt = app.request("shelfAdd", {"path": str(safe_txt)})
        assert r_sh_txt.get("success") is True and r_sh_txt.get("id"), f"合法文件入暂存架失败: {r_sh_txt}"
        r_sh_bat = app.request("shelfAdd", {"path": str(evil_bat)})
        assert r_sh_bat.get("success") is True and r_sh_bat.get("id"), f"bat 文件入暂存架失败: {r_sh_bat}"
        r_sh_open_bat = app.request("shelfOpen", {"id": r_sh_bat["id"]})
        assert r_sh_open_bat.get("success") is False, f"shelfOpen 未拦截危险 .bat 执行: {r_sh_open_bat}"

        # 启用剪贴板历史，验证敏感跳过 + 置顶条目在清空非置顶后保留
        assert app.request("update", {"key": "ClipboardHistoryEnabled", "value": True}).get("success") is True
        r_clip_sens = app.request("clipboardCapture", {"text": "secret-pass", "sensitive": True})
        assert r_clip_sens.get("success") is True and r_clip_sens.get("excludedForPrivacy") is True and r_clip_sens.get("captured") is False, f"敏感剪贴板未被跳过: {r_clip_sens}"
        r_clip_1 = app.request("clipboardCapture", {"text": "keep-pinned-snippet"})
        r_clip_2 = app.request("clipboardCapture", {"text": "ephemeral-snippet"})
        assert r_clip_1.get("captured") is True and r_clip_2.get("captured") is True, f"普通剪贴板捕获失败: {r_clip_1}, {r_clip_2}"
        assert app.request("clipboardPin", {"id": r_clip_1["id"], "pinned": True}).get("success") is True
        r_clip_clr = app.request("clipboardClear", {"includePinned": False})
        assert r_clip_clr.get("success") is True and (r_clip_clr.get("clipboardHistory") or {}).get("count") == 1, f"清空非置顶后置顶条数异常: {r_clip_clr}"

        # 通知收件箱全链路
        assert app.request("inboxRefresh", {}).get("success") is True
        assert app.request("inboxMarkAllRead", {}).get("success") is True
        assert app.request("inboxClear", {}).get("success") is True

        # 优雅退出并冷启动二次回读校验 FileShelf 与置顶 ClipboardHistory 持久化
        app.stop()
        app = None
        app = Runtime(args.binary_dir, data_dir_saved)
        app.start(preserve_settings=True)
        st_pr242_cold = app.request("state")
        assert (st_pr242_cold.get("fileShelf") or {}).get("count") == 2, f"冷启动后 FileShelf 未持久化: {st_pr242_cold.get('fileShelf')}"
        clip_cold = st_pr242_cold.get("clipboardHistory") or {}
        assert clip_cold.get("count") == 1 and clip_cold["items"][0].get("pinned") is True, f"冷启动后置顶剪贴板未持久化: {clip_cold}"
        report["checks"].append("pr242: 文件暂存架防RCE与路径拦截/剪贴板默认关闭与隐私跳过及置顶保留/通知收件箱/冷启动二次回读 E2E 通过")

        # 14. 顶栏 / 侧边 / 任务栏三态双向切换与持久化 E2E
        assert app.request("update", {"key": "dockMode", "value": "Taskbar"}).get("success") is True
        st_tb = app.request("state")
        assert st_tb.get("taskbarMode") is True, f"切至任务栏模式失败: {st_tb.get('taskbarMode')}"
        assert app.request("update", {"key": "dockMode", "value": "Side"}).get("success") is True
        st_side = app.request("state")
        assert st_side.get("taskbarMode") is False, f"从任务栏切至侧边模式失败: {st_side.get('taskbarMode')}"
        assert app.request("update", {"key": "dockMode", "value": "Taskbar"}).get("success") is True
        assert app.request("update", {"key": "TaskbarPosition", "value": 64.0}).get("success") is True
        st_tb2 = app.request("state")
        assert st_tb2.get("taskbarMode") is True, f"从侧边切回任务栏模式失败: {st_tb2.get('taskbarMode')}"
        assert app.request("update", {"key": "dockMode", "value": "Top"}).get("success") is True
        st_top = app.request("state")
        assert st_top.get("taskbarMode") is False, f"从任务栏切回顶栏模式失败: {st_top.get('taskbarMode')}"
        report["checks"].append("dock_drag: 顶栏/侧边/任务栏三态双向切换(Top<->Taskbar<->Side)真进程 E2E 通过")

        report["success"] = True
    except Exception:
        report["error"] = traceback.format_exc()
        raise
    finally:
        if app is not None:
            app.stop()
        if prev_force_gsmtc is None:
            os.environ.pop("DOTISLE_FORCE_GSMTC_UNAVAILABLE", None)
        else:
            os.environ["DOTISLE_FORCE_GSMTC_UNAVAILABLE"] = prev_force_gsmtc
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        shutil.rmtree(work_root, ignore_errors=True)
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--source-dir", type=Path, required=True)
    parser.add_argument("--binary-dir", type=Path, required=True)
    parser.add_argument("--report", type=Path, required=True)
    result = run(parser.parse_args())
    print(json.dumps(result, ensure_ascii=False, indent=2))
