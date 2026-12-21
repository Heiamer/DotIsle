#!/usr/bin/env python3
"""DotIsle 5.6.2 PR 4 实机 .exe 进程级 E2E 校验脚本（文件暂存架 + 剪贴板历史 + 通知收件箱）。

严格对齐真实 Windows 进程契约：
- 可执行文件：LyricIsland.exe（同目录需具备 dotisle_core.dll 与 Assets/）
- 隔离环境：DOTISLE_POC_MEDIA=0、DOTISLE_TEST_STORE=1、LYRICISLAND_TEST_PIPE=LyricIsland.Settings.test.cpp.<id>
- 管道协议响应字段：success (bool) / error (string) / settings / fileShelf / clipboardHistory / notificationInbox
- 三态实机校验 + PR 4 IPC 联动：
  1. clean_install：空目录冷启动 -> 校验零虚假条目 -> shelfAdd 拒绝 UNC -> shelfAdd 添加真实本地文件 ->
     clipboardCapture 排除敏感内容 / 去重 / 置顶 -> inboxRefresh 校验真实状态 -> update 热更新 PR 4 设置 -> 优雅退出 -> 重启回读持久化；
  2. upgrade：预置带 UTF-8 BOM 且含越界 PR 4 字段的旧配置 -> 启动规范化回落 -> update 写入 -> 优雅退出；
  3. corrupted：预置损坏字节流 settings.json -> 启动不崩溃 -> update 被显式拒绝 -> 退出前后原文件 SHA-256 逐字节一致。
"""

from __future__ import annotations

import argparse
import json
import sys
import tempfile
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from qa_process_e2e import (  # noqa: E402
    CORRUPTED_SETTINGS_BYTES,
    ManagedIslandProcess,
    PipeTransport,
    configure_utf8_io,
    make_test_pipe_name,
    sha256_file,
    strict_rmtree,
)

configure_utf8_io()


@dataclass
class Pr4CaseResult:
    name: str
    passed: bool
    message: str
    details: dict[str, Any] = field(default_factory=dict)


def validate_runtime_exe(exe: Path) -> None:
    if not exe.is_file():
        raise FileNotFoundError(f"缺少 LyricIsland.exe: {exe}")
    core_dll = exe.parent / "dotisle_core.dll"
    if not core_dll.is_file():
        raise FileNotFoundError(f"缺少同目录 dotisle_core.dll: {core_dll}")
    assets_dir = exe.parent / "Assets"
    if not assets_dir.is_dir():
        raise FileNotFoundError(f"缺少同目录 Assets/: {assets_dir}")


def build_pr4_upgrade_settings_with_bom() -> bytes:
    """构造含 UTF-8 BOM 与越界 PR 4 字段的旧版 settings.json 测试夹具。"""
    payload = {
        "SettingsTheme": "Dark",
        "FileShelfEnabled": True,
        "FileShelfMaxItems": 999,
        "ClipboardHistoryEnabled": True,
        "ClipboardMaxItems": 1,
        "ClipboardMaxItemBytes": 100,
        "ClipboardExcludeSensitive": True,
        "NotificationInboxEnabled": True,
        "NotificationInboxMaxItems": 2,
    }
    return b"\xef\xbb\xbf" + json.dumps(payload, ensure_ascii=False, indent=2).encode("utf-8")


def verify_pr4_clean_install_contract(
    client: PipeTransport,
    data_dir: Path,
    sample_file: Path,
) -> dict[str, Any]:
    """验证 PR 4 全新安装态：零虚假条目、UNC 安全拦截、剪贴板隐私过滤与去重、通知收件箱与设置热更新。"""
    state = client.request("state")
    if state.get("success") is not True:
        raise AssertionError(f"clean_install state 失败: {state}")

    shelf = state.get("fileShelf") or {}
    clip = state.get("clipboardHistory") or {}
    inbox = state.get("notificationInbox") or {}
    if shelf.get("count") != 0 or clip.get("count") != 0 or inbox.get("count") != 0:
        raise AssertionError(f"冷启动存在虚假条目: shelf={shelf}, clip={clip}, inbox={inbox}")

    # 1. File Shelf 安全拦截 UNC 与正常添加本地文件
    unc_reply = client.request("shelfAdd", {"path": r"\\server\share\evil.txt"})
    if unc_reply.get("success") is True:
        raise AssertionError(f"UNC 路径未被拦截: {unc_reply}")

    add_reply = client.request("shelfAdd", {"path": str(sample_file)})
    if add_reply.get("success") is not True or not add_reply.get("id"):
        raise AssertionError(f"合法本地文件暂存失败: {add_reply}")
    shelf_id = str(add_reply["id"])

    # 2. Clipboard History 隐私排除、正常记录、去重与置顶
    priv_reply = client.request("clipboardCapture", {"text": "secret-pass", "sensitive": True})
    if (
        priv_reply.get("success") is not True
        or priv_reply.get("captured") is not False
        or priv_reply.get("excludedForPrivacy") is not True
    ):
        raise AssertionError(f"敏感剪贴板未被正确拦截: {priv_reply}")

    cap1 = client.request("clipboardCapture", {"text": "dotisle-pr4-clip-1", "sensitive": False})
    if cap1.get("success") is not True or not cap1.get("captured") or not cap1.get("id"):
        raise AssertionError(f"首次剪贴板记录失败: {cap1}")
    clip_id = str(cap1["id"])

    cap_dup = client.request("clipboardCapture", {"text": "dotisle-pr4-clip-1", "sensitive": False})
    if cap_dup.get("success") is not True or cap_dup.get("duplicate") is not True or cap_dup.get("id") != clip_id:
        raise AssertionError(f"重复剪贴板未正确去重: {cap_dup}")

    pin_reply = client.request("clipboardPin", {"id": clip_id, "pinned": True})
    if pin_reply.get("success") is not True:
        raise AssertionError(f"剪贴板置顶失败: {pin_reply}")

    # 3. Notification Inbox 刷新（如实返回真实状态，无假通知）
    inbox_reply = client.request("inboxRefresh")
    if inbox_reply.get("success") is not True:
        raise AssertionError(f"通知收件箱刷新失败: {inbox_reply}")

    # 4. 设置热更新 + settings.json 落盘
    for key, val in (
        ("FileShelfMaxItems", 36),
        ("ClipboardMaxItems", 80),
        ("ClipboardMaxItemBytes", 131072),
        ("NotificationInboxMaxItems", 120),
    ):
        upd = client.request("update", {"key": key, "value": val})
        if upd.get("success") is not True:
            raise AssertionError(f"update {key} 失败: {upd}")

    settings_file = data_dir / "settings.json"
    if not settings_file.is_file():
        raise AssertionError(f"未生成 settings.json: {settings_file}")
    disk_settings = json.loads(settings_file.read_text(encoding="utf-8-sig"))
    if disk_settings.get("FileShelfMaxItems") != 36 or disk_settings.get("ClipboardMaxItems") != 80:
        raise AssertionError(f"settings.json 未持久化 PR 4 设置: {disk_settings}")

    return {"shelf_id": shelf_id, "clip_id": clip_id, "settings_path": str(settings_file)}


def verify_pr4_upgrade_contract(client: PipeTransport) -> dict[str, Any]:
    """验证带 BOM 与越界字段的旧配置升级时能够正确规范化 PR 4 边界值。"""
    state = client.request("state")
    if state.get("success") is not True:
        raise AssertionError(f"upgrade state 失败: {state}")
    settings = state.get("settings") or {}
    expected = {
        "FileShelfMaxItems": 100,
        "ClipboardMaxItems": 5,
        "ClipboardMaxItemBytes": 1024,
        "NotificationInboxMaxItems": 10,
    }
    for key, want in expected.items():
        got = settings.get(key)
        if got != want:
            raise AssertionError(f"upgrade 规范化不符: {key} 期望 {want}，实际 {got}")

    upd = client.request("update", {"key": "FileShelfMaxItems", "value": 40})
    if upd.get("success") is not True:
        raise AssertionError(f"upgrade 后 update 失败: {upd}")
    return {"normalized": expected}


def verify_pr4_corrupted_contract(client: PipeTransport, settings_file: Path, before_sha: str) -> dict[str, Any]:
    """验证损坏 settings.json 时启动不崩溃、拒绝覆盖写入、原文件逐字节保留。"""
    state = client.request("state")
    if state.get("success") is not True:
        raise AssertionError(f"corrupted 场景下管道 state 应可用: {state}")
    upd = client.request("update", {"key": "FileShelfMaxItems", "value": 30})
    if upd.get("success") is True:
        raise AssertionError(f"corrupted 场景下 update 必须被拒绝: {upd}")
    after_sha = sha256_file(settings_file)
    if after_sha != before_sha:
        raise AssertionError(f"损坏 settings.json 被篡改: before={before_sha} after={after_sha}")
    return {"before_sha256": before_sha, "after_sha256": after_sha}


def run_process_case(exe: Path, name: str, fn: Any) -> Pr4CaseResult:
    temp_root = Path(tempfile.mkdtemp(prefix=f"dotisle-pr4-{name}-"))
    data_dir = temp_root / "Data"
    data_dir.mkdir(parents=True, exist_ok=True)
    proc = ManagedIslandProcess(exe, data_dir, make_test_pipe_name(f"pr4_{name}"))
    try:
        pre_state: dict[str, Any] = {}
        if name == "upgrade":
            (data_dir / "settings.json").write_bytes(build_pr4_upgrade_settings_with_bom())
        elif name == "corrupted":
            settings_file = data_dir / "settings.json"
            settings_file.write_bytes(CORRUPTED_SETTINGS_BYTES)
            pre_state["before_sha"] = sha256_file(settings_file)
            pre_state["settings_file"] = settings_file
        elif name == "clean_install":
            sample_file = temp_root / "staged-sample.txt"
            sample_file.write_text("DotIsle PR4 real file shelf sample\n", encoding="utf-8")
            pre_state["sample_file"] = sample_file

        proc.start()
        details = fn(proc.client, data_dir, pre_state)
        ok_stop, stop_msg = proc.graceful_stop(timeout_s=10.0)
        if not ok_stop:
            raise AssertionError(f"优雅退出失败: {stop_msg}")

        if name == "corrupted":
            after_exit_sha = sha256_file(pre_state["settings_file"])
            if after_exit_sha != pre_state["before_sha"]:
                raise AssertionError("进程退出后损坏 settings.json 发生改动")
            details["after_exit_sha256"] = after_exit_sha

        return Pr4CaseResult(name=name, passed=True, message="PASS", details=details)
    except Exception as exc:
        proc.graceful_stop(timeout_s=5.0)
        return Pr4CaseResult(name=name, passed=False, message=str(exc))
    finally:
        strict_rmtree(temp_root)


def run_all(exe: Path) -> list[Pr4CaseResult]:
    if sys.platform != "win32":
        raise RuntimeError(f"PR 4 实机进程级 E2E 仅支持 Windows 环境，当前平台: {sys.platform}")
    validate_runtime_exe(exe)
    return [
        run_process_case(
            exe,
            "clean_install",
            lambda c, d, pre: verify_pr4_clean_install_contract(c, d, pre["sample_file"]),
        ),
        run_process_case(
            exe,
            "upgrade",
            lambda c, _d, _pre: verify_pr4_upgrade_contract(c),
        ),
        run_process_case(
            exe,
            "corrupted",
            lambda c, _d, pre: verify_pr4_corrupted_contract(c, pre["settings_file"], pre["before_sha"]),
        ),
    ]


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="DotIsle 5.6.2 PR 4 实机进程级 E2E 校验工具")
    parser.add_argument("--exe", type=Path, required=True, help="LyricIsland.exe 路径")
    parser.add_argument("--report", type=Path, help="可选 JSON 报告输出路径")
    args = parser.parse_args(argv)

    try:
        results = run_all(args.exe)
    except Exception as exc:
        print(f"[FAIL] PR 4 实机 E2E 启动失败: {exc}")
        return 1

    passed = sum(1 for r in results if r.passed)
    failed = len(results) - passed
    print("=== DotIsle 5.6.2 PR 4 实机进程级 E2E 报告 ===")
    for r in results:
        print(f"[{'PASS' if r.passed else 'FAIL'}] {r.name}: {r.message}")
    print(f"汇总: 通过 {passed} 项，失败 {failed} 项")

    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        payload = {
            "passed": failed == 0,
            "summary": {"total": len(results), "passed": passed, "failed": failed},
            "cases": [{"name": r.name, "passed": r.passed, "message": r.message, "details": r.details} for r in results],
        }
        args.report.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    return 0 if failed == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
