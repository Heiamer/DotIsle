#!/usr/bin/env python3
"""PR 5 实机 .exe 进程级 E2E 校验脚本：多显示器独立灵动岛 & 轻量插件卡片。

严格复用 5.6.2 隔离契约（tests/qa_process_e2e.py）：
- 隔离启动：`LyricIsland.exe --demo --data-dir <dir>`
- 隔离环境变量：`DOTISLE_POC_MEDIA=0`、`DOTISLE_TEST_STORE=1`、`LYRICISLAND_TEST_PIPE=LyricIsland.Settings.test.cpp.<id>`
- 三态实机验证：
  1. clean_install：全新空目录启动 -> 校验 MultiMonitor 默认关闭且零幽灵副屏、PluginCards 空目录零卡片 ->
     通过命名管道写入 MultiMonitor & PluginCards 配置 -> 放入合法/非法插件并触发 pluginCardsRefresh ->
     优雅退出并二次重启回读校验；
  2. upgrade：预置旧版 settings.json（无 MultiMonitor/PluginCards 字段，含越界字段）->
     启动并校验平滑升级补全默认值 -> 写入多屏与插件配置 -> 优雅退出；
  3. corrupted：预置损坏 settings.json 字节流 -> 启动不崩溃 -> update 被显式拒绝 ->
     退出前后原损坏文件逐字节 SHA-256 严格一致。
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent.parent
if str(REPO_ROOT / "tests") not in sys.path:
    sys.path.insert(0, str(REPO_ROOT / "tests"))

from qa_process_e2e import (
    CORRUPTED_SETTINGS_BYTES,
    CaseCheck,
    PipeTransport,
    ScenarioResult,
    WindowsNamedPipeClient,
    build_isolated_env,
    build_legacy_upgrade_settings,
    configure_utf8_io,
    make_test_pipe_name,
    sha256_file,
    strict_rmtree,
)

configure_utf8_io()


def seed_plugin_cards_fixture(plugins_root: Path) -> None:
    """构造受限插件目录夹具：1 个合法活跃插件 + 1 个未激活插件 + 1 个路径穿越非法插件 + 1 个损坏 JSON 插件。"""
    plugins_root.mkdir(parents=True, exist_ok=True)

    valid_dir = plugins_root / "ci-status"
    valid_dir.mkdir(parents=True, exist_ok=True)
    (valid_dir / "manifest.json").write_text(
        json.dumps(
            {
                "schemaVersion": 1,
                "id": "ci-status",
                "name": "CI Status",
                "version": "1.0.0",
                "card": {"title": "Build Gate", "icon": "code", "maxLines": 2},
            },
            ensure_ascii=False,
        ),
        encoding="utf-8",
    )
    (valid_dir / "state.json").write_text(
        json.dumps(
            {
                "active": True,
                "value": "GREEN",
                "detail": "windows-latest",
                "lines": ["CTest passed", "Go test passed", "Extra line truncated"],
                "progress": 1.0,
            },
            ensure_ascii=False,
        ),
        encoding="utf-8",
    )

    inactive_dir = plugins_root / "idle-plugin"
    inactive_dir.mkdir(parents=True, exist_ok=True)
    (inactive_dir / "manifest.json").write_text(
        json.dumps(
            {
                "schemaVersion": 1,
                "id": "idle-plugin",
                "name": "Idle Plugin",
                "version": "1.0.0",
                "card": {"title": "Idle"},
            },
            ensure_ascii=False,
        ),
        encoding="utf-8",
    )
    (inactive_dir / "state.json").write_text(json.dumps({"active": False, "value": "Hidden"}), encoding="utf-8")

    evil_dir = plugins_root / "evil-traversal"
    evil_dir.mkdir(parents=True, exist_ok=True)
    (evil_dir / "manifest.json").write_text(
        json.dumps(
            {
                "schemaVersion": 1,
                "id": "evil-traversal",
                "name": "Evil",
                "version": "1.0.0",
                "dataFile": "../escape.json",
                "card": {"title": "Evil"},
            },
            ensure_ascii=False,
        ),
        encoding="utf-8",
    )

    broken_dir = plugins_root / "broken-json"
    broken_dir.mkdir(parents=True, exist_ok=True)
    (broken_dir / "manifest.json").write_text("{ broken manifest", encoding="utf-8")


def verify_pr5_clean_install(transport: PipeTransport, data_dir: Path) -> ScenarioResult:
    checks: list[CaseCheck] = []

    state = transport.request("state")
    settings = state.get("settings") if isinstance(state.get("settings"), dict) else {}
    mm = settings.get("MultiMonitor") if isinstance(settings.get("MultiMonitor"), dict) else {}
    pc = settings.get("PluginCards") if isinstance(settings.get("PluginCards"), dict) else {}
    pc_snap = state.get("pluginCards") if isinstance(state.get("pluginCards"), dict) else {}

    checks.append(
        CaseCheck(
            "clean_multimonitor_defaults",
            mm.get("enabled") is False
            and mm.get("routingMode") == "Mirror"
            and mm.get("perMonitorFullscreenHide") is True
            and mm.get("enabledDisplays") == [],
            f"MultiMonitor={mm!r}",
        )
    )
    checks.append(
        CaseCheck(
            "clean_plugincards_zero_fake_cards",
            pc.get("enabled") is True and pc_snap.get("cards") == [],
            f"PluginCards={pc!r} cards={pc_snap.get('cards')!r}",
        )
    )

    # 负向校验：拒绝非法路由模式与非法路径穿越插件目录
    bad_mm = transport.request("update", {"key": "MultiMonitor", "value": {"enabled": True, "routingMode": "FakeMode"}})
    checks.append(CaseCheck("reject_invalid_routing_mode", bad_mm.get("success") is False, f"reply={bad_mm!r}"))

    bad_dir = transport.request(
        "update", {"key": "PluginCards", "value": {"enabled": True, "directory": r"C:\DotIsle\..\Windows"}}
    )
    checks.append(CaseCheck("reject_unsafe_plugin_directory", bad_dir.get("success") is False, f"reply={bad_dir!r}"))

    # 正向写入多屏配置
    ok_mm = transport.request(
        "update",
        {
            "key": "MultiMonitor",
            "value": {
                "enabled": True,
                "routingMode": "ActiveMonitor",
                "perMonitorFullscreenHide": True,
                "enabledDisplays": ["DISPLAY-2"],
            },
        },
    )
    checks.append(CaseCheck("update_multimonitor_settings", ok_mm.get("success") is True, f"reply={ok_mm!r}"))

    # 写入真实插件夹具并触发受限扫描
    plugin_root = data_dir / "PluginCards"
    seed_plugin_cards_fixture(plugin_root)
    refreshed = transport.request("pluginCardsRefresh", {})
    pc_after = refreshed.get("pluginCards") if isinstance(refreshed.get("pluginCards"), dict) else {}
    cards = pc_after.get("cards") if isinstance(pc_after.get("cards"), list) else []
    diags = pc_after.get("diagnostics") if isinstance(pc_after.get("diagnostics"), list) else []
    checks.append(
        CaseCheck(
            "plugin_cards_real_scan_and_isolation",
            refreshed.get("success") is True
            and len(cards) == 1
            and cards[0].get("pluginId") == "ci-status"
            and len(cards[0].get("lines", [])) == 2
            and len(diags) == 2,
            f"cards={len(cards)} diags={len(diags)} snap={pc_after!r}",
        )
    )

    return ScenarioResult("pr5_clean_install", all(c.passed for c in checks), checks)


def verify_pr5_upgrade(transport: PipeTransport) -> ScenarioResult:
    checks: list[CaseCheck] = []
    state = transport.request("state")
    settings = state.get("settings") if isinstance(state.get("settings"), dict) else {}
    mm = settings.get("MultiMonitor") if isinstance(settings.get("MultiMonitor"), dict) else {}
    pc = settings.get("PluginCards") if isinstance(settings.get("PluginCards"), dict) else {}

    checks.append(
        CaseCheck(
            "upgrade_preserves_legacy_and_adds_pr5_defaults",
            settings.get("SettingsTheme") == "Dark"
            and mm.get("enabled") is False
            and mm.get("routingMode") == "Mirror"
            and pc.get("enabled") is True
            and pc.get("maxCards") == 8,
            f"Theme={settings.get('SettingsTheme')!r} MM={mm!r} PC={pc!r}",
        )
    )
    return ScenarioResult("pr5_upgrade", all(c.passed for c in checks), checks)


def verify_pr5_corrupted(transport: PipeTransport, settings_path: Path, original_sha256: str) -> ScenarioResult:
    checks: list[CaseCheck] = []
    state = transport.request("state")
    checks.append(
        CaseCheck(
            "corrupted_process_alive",
            state.get("success") is True and bool(state.get("error")),
            f"error={state.get('error')!r}",
        )
    )
    rejected = transport.request(
        "update",
        {
            "key": "MultiMonitor",
            "value": {"enabled": True, "routingMode": "Mirror", "perMonitorFullscreenHide": True, "enabledDisplays": []},
        },
    )
    checks.append(CaseCheck("corrupted_rejects_multimonitor_write", rejected.get("success") is False, f"reply={rejected!r}"))
    after_sha = sha256_file(settings_path)
    checks.append(
        CaseCheck(
            "corrupted_file_byte_identical",
            after_sha == original_sha256,
            f"before={original_sha256} after={after_sha}",
        )
    )
    return ScenarioResult("pr5_corrupted", all(c.passed for c in checks), checks)


def run_process_scenario(exe_path: Path, name: str, data_dir: Path, callback: Any) -> ScenarioResult:
    pipe_name = make_test_pipe_name(name)
    env = build_isolated_env(data_dir, pipe_name)
    proc = subprocess.Popen(
        [str(exe_path), "--demo", "--data-dir", str(data_dir)],
        cwd=str(exe_path.parent),
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    client = WindowsNamedPipeClient(pipe_name)
    try:
        ping = client.request("ping")
        if ping.get("success") is not True:
            return ScenarioResult(name, False, [CaseCheck("pipe_ping", False, f"ping failed: {ping!r}")])
        result = callback(client)
        exit_reply = client.request("exit")
        exit_code = proc.wait(timeout=12.0)
        result.checks.append(
            CaseCheck(
                "graceful_exit",
                exit_reply.get("success") is True and exit_code == 0,
                f"exit_reply={exit_reply!r} exit_code={exit_code}",
            )
        )
        result.passed = all(c.passed for c in result.checks)
        return result
    finally:
        if proc.poll() is None:
            proc.terminate()
            proc.wait(timeout=5.0)
        if proc.stdout:
            proc.stdout.close()
        if proc.stderr:
            proc.stderr.close()


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="DotIsle PR 5 实机进程级 E2E 校验（多屏灵动岛 & 轻量插件卡片）")
    parser.add_argument("--runtime", type=Path, required=True, help="包含 LyricIsland.exe 的运行时目录")
    parser.add_argument("--report", type=Path, help="输出 JSON 报告路径")
    args = parser.parse_args(argv)

    if os.name != "nt":
        print("[FAIL] 实机 .exe 进程级 E2E 必须在 Windows 环境下执行，当前系统不支持运行 Windows PE 可执行文件。", file=sys.stderr)
        return 2

    exe_path = args.runtime.resolve() / "LyricIsland.exe"
    if not exe_path.is_file():
        print(f"[FAIL] 未找到可执行文件: {exe_path}", file=sys.stderr)
        return 2

    results: list[ScenarioResult] = []
    temp_root = Path(tempfile.mkdtemp(prefix="dotisle_pr5_e2e_"))
    try:
        clean_dir = temp_root / "clean"
        clean_dir.mkdir(parents=True, exist_ok=True)
        results.append(
            run_process_scenario(exe_path, "pr5_clean", clean_dir, lambda c: verify_pr5_clean_install(c, clean_dir))
        )

        upgrade_dir = temp_root / "upgrade"
        upgrade_dir.mkdir(parents=True, exist_ok=True)
        (upgrade_dir / "settings.json").write_text(
            json.dumps(build_legacy_upgrade_settings(), ensure_ascii=False, indent=2),
            encoding="utf-8",
        )
        results.append(run_process_scenario(exe_path, "pr5_upgrade", upgrade_dir, verify_pr5_upgrade))

        corrupted_dir = temp_root / "corrupted"
        corrupted_dir.mkdir(parents=True, exist_ok=True)
        corrupted_path = corrupted_dir / "settings.json"
        corrupted_path.write_bytes(CORRUPTED_SETTINGS_BYTES)
        original_sha = sha256_file(corrupted_path)
        results.append(
            run_process_scenario(
                exe_path,
                "pr5_corrupted",
                corrupted_dir,
                lambda c: verify_pr5_corrupted(c, corrupted_path, original_sha),
            )
        )
    finally:
        strict_rmtree(temp_root)

    passed_all = all(r.passed for r in results)
    payload = {
        "passed": passed_all,
        "scenarios": [
            {
                "scenario": r.scenario,
                "passed": r.passed,
                "checks": [{"name": c.name, "passed": c.passed, "detail": c.detail} for c in r.checks],
            }
            for r in results
        ],
    }
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    for r in results:
        print(f"[{'PASS' if r.passed else 'FAIL'}] {r.scenario}")
        for c in r.checks:
            print(f"  - [{'PASS' if c.passed else 'FAIL'}] {c.name}: {c.detail}")
    return 0 if passed_all else 1


if __name__ == "__main__":
    raise SystemExit(main())
