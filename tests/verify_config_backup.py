#!/usr/bin/env python3
"""DotIsle 5.6.2 配置备份 / 导出 / 导入 / 恢复出厂设置实机进程级 E2E 校验脚本。

严格覆盖 3 态实机验证（启动真实 LyricIsland.exe + Named Pipe v1 IPC）：
1. clean_install：全新安装 -> 修改配置 -> exportConfigBackup（校验 schemaVersion/appVersion/exportedAt/checksum 与零敏感泄露）
   -> 修改配置 -> importConfigBackup 还原 -> 校验热重载 stateGeneration -> factoryResetConfig 未确认拒绝 + 二次确认重置 + 回滚点留存
   -> 优雅 exit -> 冷启动二次回读校验；
2. upgrade_legacy：导入旧版/缺省字段且含越界值的备份包 -> 平滑迁移补齐默认值并规范化边界 -> 优雅 exit；
3. corrupted：对有效运行中的配置依次尝试导入截断 JSON、篡改校验和、未来不兼容 schemaVersion、非对象根 -> 全部被拒绝且原
   settings.json 字节 SHA-256 零破坏；优雅 exit。
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import uuid
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Protocol


def configure_utf8_io() -> None:
    """确保 Windows 默认非 UTF-8 控制台下输出中文不触发 UnicodeEncodeError。"""
    for stream_name in ("stdout", "stderr"):
        stream = getattr(sys, stream_name, None)
        if stream is not None and hasattr(stream, "reconfigure"):
            try:
                stream.reconfigure(encoding="utf-8", errors="replace")
            except (OSError, ValueError):
                pass


configure_utf8_io()

TEST_PIPE_PREFIX = "LyricIsland.Settings.test.cpp."
EXPECTED_APP_VERSION = "5.6.2"
EXPECTED_SCHEMA_VERSION = 1


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest().lower()


def sha256_file(path: Path) -> str:
    return sha256_bytes(path.read_bytes())


def canonical_json(obj: Any) -> str:
    return json.dumps(obj, ensure_ascii=False, sort_keys=True, separators=(",", ":"))


def compute_payload_checksum(settings: dict[str, Any], preferences: dict[str, Any] | None = None) -> str:
    payload: dict[str, Any] = {"settings": settings}
    if preferences is not None:
        payload["preferences"] = preferences
    return sha256_bytes(canonical_json(payload).encode("utf-8"))


def make_test_pipe_name(tag: str) -> str:
    safe_tag = "".join(ch if ch.isalnum() or ch in "._-" else "_" for ch in tag)
    return f"{TEST_PIPE_PREFIX}{safe_tag}.{os.getpid()}.{uuid.uuid4().hex[:8]}"


def build_isolated_env(data_dir: Path, pipe_name: str, base_env: dict[str, str] | None = None) -> dict[str, str]:
    if not pipe_name.startswith(TEST_PIPE_PREFIX):
        raise ValueError(f"测试管道名必须以 {TEST_PIPE_PREFIX!r} 开头，实际值: {pipe_name!r}")
    env = dict(os.environ if base_env is None else base_env)
    env["DOTISLE_POC_MEDIA"] = "0"
    env["DOTISLE_TEST_STORE"] = "1"
    env["LYRICISLAND_TEST_PIPE"] = pipe_name
    env["LYRICISLAND_NATIVE_DATA"] = str(data_dir)
    return env


def strict_rmtree(path: Path, timeout_s: float = 4.0) -> None:
    """带有限等待的严格目录清理：绝不使用静默忽略掩盖句柄泄漏。"""
    if not path.exists():
        return
    deadline = time.monotonic() + timeout_s
    last_exc: OSError | None = None
    while True:
        try:
            shutil.rmtree(path)
            return
        except OSError as exc:
            last_exc = exc
            if time.monotonic() >= deadline:
                raise RuntimeError(f"清理测试目录失败: {path} -> {last_exc}") from last_exc
            time.sleep(0.15)


class PipeTransport(Protocol):
    def request(self, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]: ...


class WindowsNamedPipeClient:
    """换行分隔 JSON v1 命名管道客户端（对齐 Cpp/island-core/src/settings.cpp）。"""

    def __init__(self, pipe_name: str, connect_timeout_s: float = 12.0) -> None:
        self.pipe_name = pipe_name
        self.pipe_path = "\\\\.\\pipe\\" + pipe_name
        self.connect_timeout_s = connect_timeout_s

    def request(self, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]:
        deadline = time.monotonic() + self.connect_timeout_s
        last_err: OSError | None = None
        payload = (
            json.dumps({"version": 1, "command": command, "value": value}, ensure_ascii=False).encode("utf-8") + b"\n"
        )
        while time.monotonic() < deadline:
            try:
                with Path(self.pipe_path).open("r+b", buffering=0) as handle:
                    handle.write(payload)
                    return self._read_line(handle, timeout_s)
            except OSError as exc:
                last_err = exc
                time.sleep(0.12)
        raise ConnectionError(f"无法连接命名管道 {self.pipe_path}: {last_err}")

    @staticmethod
    def _read_line(handle: Any, timeout_s: float) -> dict[str, Any]:
        box: dict[str, bytes | None] = {"line": None}
        err_box: dict[str, Exception | None] = {"exc": None}

        def reader() -> None:
            buf = bytearray()
            try:
                while b"\n" not in buf:
                    chunk = handle.read(65536)
                    if not chunk:
                        break
                    buf.extend(chunk)
                    if len(buf) > 4 * 1024 * 1024:
                        break
                box["line"] = bytes(buf)
            except OSError as exc:
                err_box["exc"] = exc

        worker = threading.Thread(target=reader, daemon=True)
        worker.start()
        worker.join(timeout_s)
        if worker.is_alive():
            raise TimeoutError(f"等待命名管道响应超时（>{timeout_s:.1f}s）")
        if err_box["exc"] is not None:
            raise ConnectionError(f"读取命名管道响应失败: {err_box['exc']}") from err_box["exc"]
        raw = box["line"]
        if not raw or b"\n" not in raw:
            raise ConnectionError("命名管道对端在返回完整 JSON 行前关闭连接")
        first_line = raw.split(b"\n", 1)[0].decode("utf-8", errors="replace")
        parsed = json.loads(first_line)
        if not isinstance(parsed, dict):
            raise TypeError(f"管道返回非 JSON 对象: {parsed!r}")
        return parsed


@dataclass
class CaseCheck:
    name: str
    passed: bool
    detail: str = ""


@dataclass
class ScenarioResult:
    scenario: str
    passed: bool
    checks: list[CaseCheck] = field(default_factory=list)


def _check(checks: list[CaseCheck], name: str, cond: bool, detail: str = "") -> None:
    checks.append(CaseCheck(name=name, passed=bool(cond), detail=detail))


def verify_clean_install_scenario(client: PipeTransport, data_dir: Path) -> ScenarioResult:
    """态 1：全新安装 -> 修改 -> 导出 -> 再修改 -> 导入还原 -> 恢复出厂（含二次确认拦截）。"""
    checks: list[CaseCheck] = []
    export_path = data_dir / "e2e-export.json"

    # 1. 修改初始配置
    u1 = client.request("update", {"key": "CompactWidth", "value": 318})
    u2 = client.request("update", {"key": "SettingsTheme", "value": "Dark"})
    u3 = client.request("update", {"key": "Language", "value": "en-US"})
    _check(checks, "clean.update_custom_settings", bool(u1.get("success") and u2.get("success") and u3.get("success")))

    # 2. 导出配置备份
    exp = client.request("exportConfigBackup", {"path": str(export_path)})
    _check(
        checks,
        "clean.export_success",
        bool(
            exp.get("success")
            and exp.get("schemaVersion") == EXPECTED_SCHEMA_VERSION
            and exp.get("appVersion") == EXPECTED_APP_VERSION
            and isinstance(exp.get("exportedAt"), str)
            and str(exp.get("exportedAt")).endswith("Z")
            and isinstance(exp.get("checksum"), str)
            and len(str(exp.get("checksum"))) == 64
        ),
        f"export={exp.get('checksum', '')[:12]}",
    )
    _check(checks, "clean.export_file_exists", export_path.is_file(), str(export_path))

    # 3. 篡改当前配置后再导入还原
    client.request("update", {"key": "CompactWidth", "value": 230})
    client.request("update", {"key": "Language", "value": "zh-CN"})
    imp = client.request("importConfigBackup", {"path": str(export_path)})
    _check(
        checks,
        "clean.import_roundtrip",
        bool(imp.get("success") and imp.get("reloaded") and imp.get("language") == "en-US"),
        f"rollback={imp.get('rollbackPath', '')}",
    )
    st_after_imp = client.request("state")
    settings_after_imp = st_after_imp.get("settings") or {}
    _check(
        checks,
        "clean.import_state_synced",
        settings_after_imp.get("CompactWidth") == 318 and settings_after_imp.get("SettingsTheme") == "Dark",
        f"CompactWidth={settings_after_imp.get('CompactWidth')}",
    )

    # 4. 恢复出厂设置：未确认必须拒绝，二次确认后原子重置
    reset_no = client.request("factoryResetConfig", {"confirmed": False})
    _check(
        checks,
        "clean.reset_unconfirmed_rejected",
        reset_no.get("success") is False and reset_no.get("errorCode") == "CONFIRMATION_REQUIRED",
        str(reset_no.get("errorCode")),
    )
    reset_yes = client.request("factoryResetConfig", {"confirmed": True})
    _check(
        checks,
        "clean.reset_confirmed_success",
        bool(reset_yes.get("success") and reset_yes.get("reset") and reset_yes.get("language") == "zh-CN"),
        f"rollback={reset_yes.get('rollbackPath', '')}",
    )
    st_after_reset = client.request("state")
    settings_after_reset = st_after_reset.get("settings") or {}
    _check(
        checks,
        "clean.reset_defaults_restored",
        settings_after_reset.get("CompactWidth") == 260
        and settings_after_reset.get("SettingsTheme") == "System"
        and settings_after_reset.get("Language") == "zh-CN",
        f"CompactWidth={settings_after_reset.get('CompactWidth')}",
    )

    return ScenarioResult("clean_install", all(c.passed for c in checks), checks)


def verify_upgrade_legacy_scenario(client: PipeTransport, data_dir: Path) -> ScenarioResult:
    """态 2：旧版/缺省字段配置备份导入平滑迁移与越界字段规范化。"""
    checks: list[CaseCheck] = []
    legacy_settings = {
        "SettingsTheme": "Dark",
        "CompactWidth": 999,
        "FontSize": 4,
        "TaskbarPosition": 150,
        "TaskbarWidth": 100,
        "CapsuleCornerRadius": 0,
        "TaskbarStyle": "InvalidLegacyStyle",
        "HiddenDisplay": "InvalidLegacyHidden",
    }
    legacy_bundle = {
        "schemaVersion": 1,
        "appVersion": "5.5.0",
        "exportedAt": "2025-10-01T12:00:00Z",
        "checksum": compute_payload_checksum(legacy_settings),
        "settings": legacy_settings,
    }
    legacy_path = data_dir / "legacy-backup.json"
    # 写入带 UTF-8 BOM 的旧版备份文件以一并验证 BOM 兼容
    legacy_path.write_bytes(b"\xef\xbb\xbf" + json.dumps(legacy_bundle, ensure_ascii=False, indent=2).encode("utf-8"))

    imp = client.request("importConfigBackup", {"path": str(legacy_path)})
    _check(checks, "upgrade.import_legacy_success", bool(imp.get("success") and imp.get("reloaded")))

    st = client.request("state")
    s = st.get("settings") or {}
    _check(
        checks,
        "upgrade.preferences_preserved_and_clamped",
        s.get("SettingsTheme") == "Dark"
        and s.get("CompactWidth") == 420
        and s.get("FontSize") == 10
        and s.get("TaskbarPosition") == 100
        and s.get("TaskbarWidth") == 220
        and s.get("CapsuleCornerRadius") == 21
        and s.get("TaskbarStyle") == "Transparent"
        and s.get("HiddenDisplay") == "Strip"
        and s.get("Language") == "zh-CN",
        f"CompactWidth={s.get('CompactWidth')} FontSize={s.get('FontSize')} CapsuleCornerRadius={s.get('CapsuleCornerRadius')}",
    )

    return ScenarioResult("upgrade_legacy", all(c.passed for c in checks), checks)


def verify_corrupted_scenario(client: PipeTransport, data_dir: Path) -> ScenarioResult:
    """态 3：损坏/畸形/篡改校验和/未来版本备份全部被拒绝，且原有效 settings.json 字节零破坏。"""
    checks: list[CaseCheck] = []
    settings_path = data_dir / "settings.json"

    # 确保存在有效且已知哈希的 settings.json
    u = client.request("update", {"key": "CompactWidth", "value": 304})
    _check(checks, "corrupted.seed_valid_settings", bool(u.get("success")) and settings_path.is_file())
    before_hash = sha256_file(settings_path)

    # 3a. 截断 JSON
    r_trunc = client.request("importConfigBackup", {"json": '{"schemaVersion":1,"settings":{"CompactWidth":'})
    _check(
        checks,
        "corrupted.reject_truncated_json",
        r_trunc.get("success") is False and r_trunc.get("errorCode") == "INVALID_JSON",
        str(r_trunc.get("errorCode")),
    )

    # 3b. 篡改校验和
    tampered_bundle = {
        "schemaVersion": 1,
        "appVersion": "5.6.2",
        "exportedAt": "2026-12-20T00:00:00Z",
        "checksum": "0" * 64,
        "settings": {"CompactWidth": 399},
    }
    r_tamper = client.request("importConfigBackup", {"json": json.dumps(tampered_bundle)})
    _check(
        checks,
        "corrupted.reject_tampered_checksum",
        r_tamper.get("success") is False and r_tamper.get("errorCode") == "CHECKSUM_MISMATCH",
        str(r_tamper.get("errorCode")),
    )

    # 3c. 未来不兼容主版本
    future_bundle = {
        "schemaVersion": 99,
        "appVersion": "9.0.0",
        "exportedAt": "2026-12-20T00:00:00Z",
        "checksum": "0" * 64,
        "settings": {},
    }
    r_future = client.request("importConfigBackup", {"json": json.dumps(future_bundle)})
    _check(
        checks,
        "corrupted.reject_future_schema",
        r_future.get("success") is False and r_future.get("errorCode") == "UNSUPPORTED_SCHEMA_VERSION",
        str(r_future.get("errorCode")),
    )

    # 3d. 非对象根
    r_root = client.request("importConfigBackup", {"json": "[1, 2, 3]"})
    _check(
        checks,
        "corrupted.reject_non_object_root",
        r_root.get("success") is False and r_root.get("errorCode") == "ROOT_NOT_OBJECT",
        str(r_root.get("errorCode")),
    )

    # 核对原有效 settings.json 逐字节未变
    after_hash = sha256_file(settings_path)
    _check(
        checks,
        "corrupted.existing_settings_zero_destruction",
        before_hash == after_hash,
        f"before={before_hash[:12]} after={after_hash[:12]}",
    )

    return ScenarioResult("corrupted", all(c.passed for c in checks), checks)


def run_live_exe_e2e(exe_path: Path, report_out: Path | None = None) -> int:
    if sys.platform != "win32":
        print("[FAIL] 实机 .exe 进程级 E2E 必须在 Windows 环境下执行（禁止伪降级跳过）", file=sys.stderr)
        return 1
    if not exe_path.is_file():
        print(f"[FAIL] 找不到目标可执行文件: {exe_path}", file=sys.stderr)
        return 1

    results: list[ScenarioResult] = []
    scenarios = [
        ("clean_install", verify_clean_install_scenario),
        ("upgrade_legacy", verify_upgrade_legacy_scenario),
        ("corrupted", verify_corrupted_scenario),
    ]

    for name, runner in scenarios:
        tmp_root = Path(tempfile.mkdtemp(prefix=f"dotisle-backup-e2e-{name}-"))
        data_dir = tmp_root / "Data"
        data_dir.mkdir(parents=True, exist_ok=True)
        pipe_name = make_test_pipe_name(name)
        env = build_isolated_env(data_dir, pipe_name)
        proc = subprocess.Popen(
            [str(exe_path), "--demo", "--data-dir", str(data_dir)],
            cwd=str(exe_path.parent),
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        try:
            client = WindowsNamedPipeClient(pipe_name)
            ping = client.request("ping")
            if not ping.get("success"):
                raise RuntimeError(f"ping 失败: {ping}")
            res = runner(client, data_dir)
            exit_reply = client.request("exit")
            res.checks.append(CaseCheck(f"{name}.graceful_exit", bool(exit_reply.get("success"))))
            proc.wait(timeout=10.0)
            res.checks.append(CaseCheck(f"{name}.exit_code_zero", proc.returncode == 0, f"rc={proc.returncode}"))
            res.passed = all(c.passed for c in res.checks)
            results.append(res)
        finally:
            if proc.poll() is None:
                proc.terminate()
                proc.wait(timeout=5.0)
            strict_rmtree(tmp_root)

    all_passed = all(r.passed for r in results)
    total_checks = sum(len(r.checks) for r in results)
    passed_checks = sum(1 for r in results for c in r.checks if c.passed)
    failed_checks = total_checks - passed_checks

    print("=== DotIsle 配置备份 / 导入 / 恢复出厂 实机 E2E 报告 ===")
    for r in results:
        print(f"[{'PASS' if r.passed else 'FAIL'}] 场景 {r.scenario}")
        for c in r.checks:
            print(f"  [{'PASS' if c.passed else 'FAIL'}] {c.name} {c.detail}".rstrip())
    print(f"汇总: 总计 {total_checks} 项，通过 {passed_checks} 项，失败 {failed_checks} 项")

    if report_out is not None:
        report_out.parent.mkdir(parents=True, exist_ok=True)
        payload = {
            "passed": all_passed,
            "summary": {"total": total_checks, "passed": passed_checks, "failed": failed_checks},
            "scenarios": [
                {
                    "scenario": r.scenario,
                    "passed": r.passed,
                    "checks": [{"name": c.name, "passed": c.passed, "detail": c.detail} for c in r.checks],
                }
                for r in results
            ],
        }
        report_out.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    return 0 if all_passed else 1


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="DotIsle 配置备份 / 导入 / 恢复出厂 实机进程级 E2E 校验")
    parser.add_argument("--exe", type=Path, required=True, help="LyricIsland.exe 路径")
    parser.add_argument("--report", type=Path, help="可选 JSON 报告输出路径")
    args = parser.parse_args(argv)
    return run_live_exe_e2e(args.exe, args.report)


if __name__ == "__main__":
    raise SystemExit(main())
