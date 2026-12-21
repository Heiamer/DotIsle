#!/usr/bin/env python3
"""DotIsle 5.6.2 日历同步（ICS / CalDAV）实机进程级 E2E 验证脚本。

覆盖维度：
1. clean_install：干净空目录启动 -> 校验默认关闭且无虚假倒计时卡片 -> 拦截 http:// 与 127.0.0.1 私有地址 ->
   写入合法 https:// 日历源与同步策略 -> 校验 settings.json 持久化且无明文凭据 -> 优雅退出并二次重启回读 ->
   确认无真实日程时不伪造 activeEvent 或 calendar 岛体组件 -> 移除日历源；
2. upgrade：预置不含 CalendarSync/CalendarSources 的旧版配置 -> 升级补齐默认配置并保留用户偏好；
3. corrupted：预置损坏 settings.json -> 启动不崩溃 -> 拒绝 calendarConfigure / calendarSourceAdd ->
   退出前后原损坏文件逐字节 SHA-256 保持一致，且无虚假倒计时卡片。
"""

from __future__ import annotations

import argparse
import json
import os
import sys
import tempfile
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

# 允许直接运行 `python3 tests/verify_calendar_e2e.py` 时导入同目录的 qa_process_e2e
_TESTS_DIR = Path(__file__).resolve().parent
if str(_TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(_TESTS_DIR))

from qa_process_e2e import (
    CORRUPTED_SETTINGS_BYTES,
    ManagedIslandProcess,
    PipeTransport,
    ScenarioResult,
    build_legacy_upgrade_settings,
    configure_utf8_io,
    make_test_pipe_name,
    sha256_bytes,
    sha256_file,
    strict_rmtree,
)

configure_utf8_io()


@dataclass
class CalendarE2EReport:
    passed: bool
    scenarios: list[ScenarioResult] = field(default_factory=list)
    runtime_exe: str = ""

    def to_dict(self) -> dict[str, Any]:
        total_checks = sum(len(s.checks) for s in self.scenarios)
        passed_checks = sum(
            sum(1 for c in s.checks if c.passed) for s in self.scenarios
        )
        return {
            "passed": self.passed,
            "runtime_exe": self.runtime_exe,
            "summary": {
                "scenarios_total": len(self.scenarios),
                "scenarios_passed": sum(1 for s in self.scenarios if s.passed),
                "checks_total": total_checks,
                "checks_passed": passed_checks,
                "checks_failed": total_checks - passed_checks,
            },
            "scenarios": [s.to_dict() for s in self.scenarios],
        }


def _extract_state(resp: dict[str, Any]) -> dict[str, Any]:
    st = resp.get("state")
    return st if isinstance(st, dict) else {}


def _extract_calendar(state: dict[str, Any]) -> dict[str, Any]:
    cal = state.get("calendarSync")
    return cal if isinstance(cal, dict) else {}


def _has_calendar_component(state: dict[str, Any]) -> bool:
    comps = state.get("components")
    if not isinstance(comps, list):
        return False
    return "calendar" in comps


def verify_clean_restart_persistence(
    restart_transport: PipeTransport, res: ScenarioResult
) -> None:
    st2_resp = restart_transport.request("state")
    st2 = _extract_state(st2_resp)
    cal2 = _extract_calendar(st2)
    cal2_cfg = cal2.get("settings") if isinstance(cal2.get("settings"), dict) else {}
    cal2_sources = cal2.get("sources") if isinstance(cal2.get("sources"), list) else []
    res.record(
        "restart_reloaded_calendar_config",
        cal2_cfg.get("enabled") is True
        and cal2_cfg.get("refreshMinutes") == 30
        and cal2_cfg.get("leadMinutes") == 10,
        f"cfg={cal2_cfg}",
    )
    res.record(
        "restart_reloaded_calendar_sources",
        len(cal2_sources) == 1
        and cal2_sources[0].get("id") == "work-ics"
        and cal2_sources[0].get("url") == "https://calendar.example.com/work/basic.ics",
        f"sources={cal2_sources}",
    )
    res.record(
        "no_fake_card_without_real_events",
        cal2.get("activeEvent") is None and not _has_calendar_component(st2),
        f"activeEvent={cal2.get('activeEvent')} components={st2.get('components')}",
    )
    rm_resp = restart_transport.request("calendarSourceRemove", {"id": "work-ics"})
    res.record(
        "calendar_source_remove_ok",
        rm_resp.get("ok") is True,
        f"err={rm_resp.get('error')}",
    )
    st3 = _extract_state(restart_transport.request("state"))
    cal3 = _extract_calendar(st3)
    cal3_sources = cal3.get("sources") if isinstance(cal3.get("sources"), list) else []
    res.record(
        "calendar_source_removed_from_state",
        len(cal3_sources) == 0,
        f"sources={cal3_sources}",
    )


def run_clean_install_calendar_checks(
    transport: PipeTransport,
    data_dir: Path,
    restart_transport: PipeTransport | None = None,
    remove_source: bool = True,
) -> ScenarioResult:
    res = ScenarioResult(scenario="clean_install_calendar", passed=True)
    settings_path = data_dir / "settings.json"

    # 1. 初始干净态：默认关闭、无日历源、无虚假日程卡片
    st_resp = transport.request("state")
    st = _extract_state(st_resp)
    cal = _extract_calendar(st)
    cal_cfg = cal.get("settings") if isinstance(cal.get("settings"), dict) else {}
    res.record("state_ok", bool(st_resp.get("ok")), f"resp={st_resp.get('ok')}")
    res.record(
        "default_disabled",
        cal_cfg.get("enabled") is False,
        f"enabled={cal_cfg.get('enabled')}",
    )
    res.record(
        "default_refresh_15",
        cal_cfg.get("refreshMinutes") == 15,
        f"refresh={cal_cfg.get('refreshMinutes')}",
    )
    res.record(
        "default_lead_15",
        cal_cfg.get("leadMinutes") == 15,
        f"lead={cal_cfg.get('leadMinutes')}",
    )
    res.record(
        "no_fake_active_event_initial",
        cal.get("activeEvent") is None,
        f"activeEvent={cal.get('activeEvent')}",
    )
    res.record(
        "no_fake_calendar_component_initial",
        not _has_calendar_component(st),
        f"components={st.get('components')}",
    )

    # 2. 负向拦截：非 HTTPS 与私有 IP 必须被拒绝
    bad_http = transport.request(
        "calendarSourceAdd",
        {
            "id": "bad-http",
            "name": "Insecure",
            "kind": "ics",
            "url": "http://calendar.example.com/a.ics",
        },
    )
    res.record(
        "reject_http_url",
        bad_http.get("ok") is False,
        f"ok={bad_http.get('ok')} err={bad_http.get('error')}",
    )

    bad_ssrf = transport.request(
        "calendarSourceAdd",
        {
            "id": "bad-ssrf",
            "name": "Loopback",
            "kind": "ics",
            "url": "https://127.0.0.1/secret.ics",
        },
    )
    res.record(
        "reject_loopback_ip",
        bad_ssrf.get("ok") is False,
        f"ok={bad_ssrf.get('ok')} err={bad_ssrf.get('error')}",
    )

    # 3. 合法配置与日历源添加
    cfg_resp = transport.request(
        "calendarConfigure", {"enabled": True, "refreshMinutes": 30, "leadMinutes": 10}
    )
    res.record(
        "calendar_configure_ok",
        cfg_resp.get("ok") is True,
        f"err={cfg_resp.get('error')}",
    )

    add_resp = transport.request(
        "calendarSourceAdd",
        {
            "id": "work-ics",
            "name": "工作日程",
            "kind": "ics",
            "url": "https://calendar.example.com/work/basic.ics",
            "username": "alice",
            "enabled": True,
        },
    )
    res.record(
        "calendar_source_add_ok",
        add_resp.get("ok") is True,
        f"err={add_resp.get('error')}",
    )

    # 4. 校验 settings.json 持久化与无明文凭据
    if settings_path.is_file():
        persisted = json.loads(settings_path.read_text(encoding="utf-8"))
        saved_cfg = persisted.get("CalendarSync") or {}
        saved_sources = persisted.get("CalendarSources") or []
        res.record(
            "settings_json_persisted",
            saved_cfg.get("enabled") is True
            and saved_cfg.get("refreshMinutes") == 30
            and saved_cfg.get("leadMinutes") == 10
            and len(saved_sources) == 1
            and saved_sources[0].get("id") == "work-ics",
            f"CalendarSync={saved_cfg} sources={len(saved_sources)}",
        )
        res.record(
            "no_plaintext_secret_in_settings_json",
            "secret" not in json.dumps(saved_sources, ensure_ascii=False).lower(),
            "checked CalendarSources JSON",
        )
    else:
        res.record("settings_json_persisted", False, f"missing {settings_path}")

    # 5. 二次重启回读校验（若提供重启后的传输句柄）
    if restart_transport is not None:
        verify_clean_restart_persistence(restart_transport, res)
    elif remove_source:
        rm_resp = transport.request("calendarSourceRemove", {"id": "work-ics"})
        res.record(
            "calendar_source_remove_ok",
            rm_resp.get("ok") is True,
            f"err={rm_resp.get('error')}",
        )

    return res


def run_upgrade_calendar_checks(
    transport: PipeTransport, data_dir: Path
) -> ScenarioResult:
    res = ScenarioResult(scenario="upgrade_calendar", passed=True)
    st_resp = transport.request("state")
    st = _extract_state(st_resp)
    cal = _extract_calendar(st)
    cal_cfg = cal.get("settings") if isinstance(cal.get("settings"), dict) else {}
    settings = st.get("settings") if isinstance(st.get("settings"), dict) else {}

    res.record("upgrade_state_ok", st_resp.get("ok") is True, f"ok={st_resp.get('ok')}")
    res.record(
        "legacy_theme_preserved",
        settings.get("SettingsTheme") == "Dark",
        f"theme={settings.get('SettingsTheme')}",
    )
    res.record(
        "upgrade_calendar_defaults_applied",
        cal_cfg.get("enabled") is False
        and cal_cfg.get("refreshMinutes") == 15
        and cal_cfg.get("leadMinutes") == 15,
        f"cal_cfg={cal_cfg}",
    )
    upd = transport.request("calendarConfigure", {"enabled": True, "leadMinutes": 20})
    res.record(
        "upgrade_calendar_configure_ok",
        upd.get("ok") is True,
        f"err={upd.get('error')}",
    )
    if (data_dir / "settings.json").is_file():
        persisted = json.loads((data_dir / "settings.json").read_text(encoding="utf-8"))
        res.record(
            "upgrade_settings_written",
            (persisted.get("CalendarSync") or {}).get("leadMinutes") == 20,
            f"CalendarSync={persisted.get('CalendarSync')}",
        )
    return res


def run_corrupted_calendar_checks(
    transport: PipeTransport,
    settings_path: Path,
    original_sha256: str,
) -> ScenarioResult:
    res = ScenarioResult(scenario="corrupted_calendar", passed=True)
    st_resp = transport.request("state")
    st = _extract_state(st_resp)
    cal = _extract_calendar(st)

    res.record(
        "corrupted_process_alive_state_ok",
        st_resp.get("ok") is True,
        f"ok={st_resp.get('ok')}",
    )
    res.record(
        "corrupted_no_fake_calendar_card",
        cal.get("activeEvent") is None and not _has_calendar_component(st),
        f"activeEvent={cal.get('activeEvent')}",
    )

    cfg_reject = transport.request("calendarConfigure", {"enabled": True})
    res.record(
        "corrupted_rejects_calendar_configure",
        cfg_reject.get("ok") is False,
        f"ok={cfg_reject.get('ok')}",
    )

    add_reject = transport.request(
        "calendarSourceAdd",
        {
            "id": "c1",
            "name": "Work",
            "kind": "ics",
            "url": "https://calendar.example.com/a.ics",
        },
    )
    res.record(
        "corrupted_rejects_calendar_source_add",
        add_reject.get("ok") is False,
        f"ok={add_reject.get('ok')}",
    )

    after_sha = sha256_file(settings_path)
    res.record(
        "corrupted_file_sha256_unchanged",
        after_sha == original_sha256,
        f"before={original_sha256} after={after_sha}",
    )
    return res


def run_live_process_e2e(exe_path: Path) -> CalendarE2EReport:
    if os.name != "nt":
        return CalendarE2EReport(
            passed=False,
            runtime_exe=str(exe_path),
            scenarios=[
                ScenarioResult(
                    "platform_guard",
                    False,
                    error="实机 .exe 进程级 E2E 必须在 Windows 环境执行",
                )
            ],
        )
    if not exe_path.is_file():
        return CalendarE2EReport(
            passed=False,
            runtime_exe=str(exe_path),
            scenarios=[
                ScenarioResult(
                    "artifact_guard", False, error=f"缺少可执行文件: {exe_path}"
                )
            ],
        )

    scenarios: list[ScenarioResult] = []
    root_tmp = Path(tempfile.mkdtemp(prefix="dotisle-cal-e2e-"))
    try:
        # 1. clean_install + 二次重启（保留 work-ics 跨重启验证 CalendarSync 与 CalendarSources 持久化）
        clean_dir = root_tmp / "clean"
        p1 = ManagedIslandProcess(
            exe_path, clean_dir, make_test_pipe_name("cal-clean-1")
        )
        p1.start()
        try:
            r_clean = run_clean_install_calendar_checks(
                p1.client, clean_dir, restart_transport=None, remove_source=False
            )
        finally:
            p1.stop_gracefully()
        # 二次重启验证 CalendarSync 与 CalendarSources 均跨重启持久化，并在重启后移除源
        p2 = ManagedIslandProcess(
            exe_path, clean_dir, make_test_pipe_name("cal-clean-2")
        )
        p2.start()
        try:
            verify_clean_restart_persistence(p2.client, r_clean)
        finally:
            p2.stop_gracefully()
        scenarios.append(r_clean)

        # 2. upgrade
        up_dir = root_tmp / "upgrade"
        up_dir.mkdir(parents=True, exist_ok=True)
        (up_dir / "settings.json").write_text(
            json.dumps(build_legacy_upgrade_settings(), ensure_ascii=False, indent=2),
            encoding="utf-8",
        )
        p3 = ManagedIslandProcess(exe_path, up_dir, make_test_pipe_name("cal-upgrade"))
        p3.start()
        try:
            scenarios.append(run_upgrade_calendar_checks(p3.client, up_dir))
        finally:
            p3.stop_gracefully()

        # 3. corrupted
        cor_dir = root_tmp / "corrupted"
        cor_dir.mkdir(parents=True, exist_ok=True)
        cor_settings = cor_dir / "settings.json"
        cor_settings.write_bytes(CORRUPTED_SETTINGS_BYTES)
        orig_sha = sha256_bytes(CORRUPTED_SETTINGS_BYTES)
        p4 = ManagedIslandProcess(
            exe_path, cor_dir, make_test_pipe_name("cal-corrupted")
        )
        p4.start()
        try:
            scenarios.append(
                run_corrupted_calendar_checks(p4.client, cor_settings, orig_sha)
            )
        finally:
            p4.stop_gracefully()
    finally:
        strict_rmtree(root_tmp)

    return CalendarE2EReport(
        passed=all(s.passed for s in scenarios),
        scenarios=scenarios,
        runtime_exe=str(exe_path),
    )


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="DotIsle 日历同步实机进程级 E2E 校验脚本"
    )
    parser.add_argument(
        "--exe", type=Path, required=True, help="已编译的 LyricIsland.exe 路径"
    )
    parser.add_argument("--report", type=Path, help="输出结构化 JSON 报告路径")
    args = parser.parse_args(argv)

    report = run_live_process_e2e(args.exe)
    summary = report.to_dict()["summary"]
    print(
        f"Calendar E2E: scenarios={summary['scenarios_passed']}/{summary['scenarios_total']} "
        f"checks={summary['checks_passed']}/{summary['checks_total']} "
        f"status={'PASS' if report.passed else 'FAIL'}"
    )
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(
            json.dumps(report.to_dict(), ensure_ascii=False, indent=2) + "\n",
            encoding="utf-8",
        )
    return 0 if report.passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
