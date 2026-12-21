#!/usr/bin/env python3
"""DotIsle 5.6.2 IM 消息聚合与 Windows UIA 正文读取实机 .exe 进程级 E2E 校验脚本。

覆盖场景：
1. clean_install：冷启动 -> 校验 state["imMessages"] -> imConfigure（总开关、UIA 开关、6 平台开关）->
   imRefresh -> imFocus（无目标会话优雅拒绝 / 测试管道安全跳过）-> imDismiss -> 优雅 exit -> 二次重启持久化回读；
2. upgrade_562：预置 5.6.2 旧配置（仅含 *MessageHintsEnabled 布尔键、无 ImAggregator）->
   冷启动校验安全迁移补全 -> imConfigure 写入 -> 优雅 exit；
3. corrupted：预置损坏 settings.json -> 启动不崩溃 -> imConfigure 显式拒绝 ->
   退出前后原损坏文件逐字节 SHA-256 完全一致（绝不静默覆盖）；
4. uia_honest_degradation：验证 UIA 开关关闭或不可用时，所有会话绝不伪造消息正文，且返回明确可观测降级状态。

零偷懒原则：
- 内置 UTF-8 stdout/stderr 配置，兼容 Windows cp1252 控制台；
- 绝不吞掉目录清理失败、盲目强杀进程或静默跳过异常；
- 缺少运行产物或非 Windows 实机运行时显式 FAIL，绝不伪造通过。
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
    """确保 Windows 默认 cp1252 等非 UTF-8 控制台输出中文不触发 UnicodeEncodeError。"""
    for stream_name in ("stdout", "stderr"):
        stream = getattr(sys, stream_name, None)
        if stream is not None and hasattr(stream, "reconfigure"):
            try:
                stream.reconfigure(encoding="utf-8", errors="replace")
            except (OSError, ValueError):
                pass


configure_utf8_io()

TEST_PIPE_PREFIX = "LyricIsland.Settings.test.cpp."
EXPECTED_PLATFORMS = ("wechat", "qq", "discord", "telegram", "dingtalk", "feishu")
HONEST_UIA_DEGRADED_STATUSES = {
    "uia_disabled",
    "uia_unavailable",
    "uia_timeout",
    "uia_empty",
    "uia_access_denied",
    "uia_window_minimized",
    "uia_throttled",
    "uia_invalid",
}
CORRUPTED_SETTINGS_BYTES = b'{"SettingsTheme": "Dark", "WeChatMessageHintsEnabled": true, BROKEN_TAIL_PRESERVE\n'


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest().upper()


def sha256_file(path: Path) -> str:
    return sha256_bytes(path.read_bytes())


def make_test_pipe_name(tag: str) -> str:
    safe_tag = "".join(ch if ch.isalnum() or ch in "._-" else "_" for ch in tag)
    return f"{TEST_PIPE_PREFIX}im.{safe_tag}.{os.getpid()}.{uuid.uuid4().hex[:8]}"


def build_isolated_env(data_dir: Path, pipe_name: str, base_env: dict[str, str] | None = None) -> dict[str, str]:
    if not pipe_name.startswith(TEST_PIPE_PREFIX):
        raise ValueError(f"测试管道名必须以 {TEST_PIPE_PREFIX!r} 开头: {pipe_name!r}")
    env = dict(os.environ if base_env is None else base_env)
    env["DOTISLE_POC_MEDIA"] = "0"
    env["DOTISLE_TEST_STORE"] = "1"
    env["LYRICISLAND_TEST_PIPE"] = pipe_name
    env["LYRICISLAND_NATIVE_DATA"] = str(data_dir)
    return env


def build_legacy_562_settings() -> dict[str, Any]:
    """构造 5.6.2 旧版 settings.json（无 ImAggregator 字段，仅含旧版 *MessageHintsEnabled）。"""
    return {
        "SettingsTheme": "Dark",
        "WeChatMessageHintsEnabled": False,
        "WeComMessageHintsEnabled": False,
        "FeishuMessageHintsEnabled": True,
        "DingTalkMessageHintsEnabled": False,
    }


def strict_rmtree(path: Path, timeout_s: float = 4.0) -> None:
    """带有限等待的严格目录清理，禁止吞掉句柄泄漏。"""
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
                raise RuntimeError(f"清理临时目录失败: {path} -> {last_exc}") from last_exc
            time.sleep(0.15)


class PipeTransport(Protocol):
    def request(self, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]: ...


class WindowsNamedPipeClient:
    """换行分隔 JSON v1 命名管道客户端。"""

    def __init__(self, pipe_name: str, connect_timeout_s: float = 12.0) -> None:
        self.pipe_name = pipe_name
        self.pipe_path = "\\\\.\\pipe\\" + pipe_name
        self.connect_timeout_s = connect_timeout_s

    def request(self, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]:
        deadline = time.monotonic() + self.connect_timeout_s
        last_err: OSError | None = None
        payload = (
            json.dumps({"version": 1, "command": command, "value": value}, ensure_ascii=False).encode("utf-8")
            + b"\n"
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
                    if len(buf) > 2 * 1024 * 1024:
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
        if not raw:
            raise ConnectionError("命名管道返回空响应")
        return json.loads(raw.decode("utf-8"))


@dataclass
class CaseResult:
    name: str
    passed: bool
    details: list[str] = field(default_factory=list)


def verify_uia_honest_degradation(im_state: dict[str, Any]) -> None:
    """校验 UIA 不可用或关闭时绝不伪造消息正文。"""
    settings = im_state.get("settings") or {}
    uia_enabled = bool(settings.get("uiaReadBody", False))
    uia_status = str(im_state.get("uiaStatus") or "")
    if not uia_enabled and uia_status not in ("", "uia_disabled"):
        raise AssertionError(f"UIA 已关闭但状态异常: {uia_status!r}")
    if uia_status and uia_status != "ok" and uia_status not in HONEST_UIA_DEGRADED_STATUSES:
        raise AssertionError(f"未知的 UIA 状态码: {uia_status!r}")

    conversations = im_state.get("conversations")
    if not isinstance(conversations, list):
        raise TypeError(f"imMessages.conversations 必须为列表: {conversations!r}")
    for conv in conversations:
        if not isinstance(conv, dict):
            raise TypeError(f"会话条目格式无效: {conv!r}")
        c_status = str(conv.get("uiaStatus") or "")
        body_source = str(conv.get("bodySource") or "none")
        body = str(conv.get("body") or "")
        if c_status != "ok" and body_source == "uia":
            raise AssertionError(f"UIA 非 ok 状态（{c_status}）却标记 bodySource=uia，疑似伪造正文: {conv!r}")
        if c_status != "ok" and body_source == "none" and body != "":
            raise AssertionError(f"UIA 降级且无 Toast 元数据时正文必须为空，实际: {body!r}")


def verify_clean_im_flow(pipe: PipeTransport, settings_path: Path) -> None:
    st = pipe.request("state")
    if st.get("success") is not True:
        raise AssertionError(f"clean state 失败: {st!r}")
    im_state = st.get("imMessages")
    if not isinstance(im_state, dict):
        raise TypeError(f"state 缺少 imMessages 快照: {st!r}")
    verify_uia_honest_degradation(im_state)

    # 配置 6 平台开关 + 开启 UIA 正文读取
    cfg_resp = pipe.request(
        "imConfigure",
        {
            "enabled": True,
            "uiaReadBody": True,
            "wechat": True,
            "qq": True,
            "discord": False,
            "telegram": True,
            "dingtalk": True,
            "feishu": True,
            "dedupeWindowSeconds": 10,
        },
    )
    if cfg_resp.get("success") is not True:
        raise AssertionError(f"imConfigure 失败: {cfg_resp!r}")
    im_after = cfg_resp.get("imMessages") or {}
    im_cfg = im_after.get("settings") or {}
    if im_cfg.get("uiaReadBody") is not True or im_cfg.get("discord") is not False:
        raise AssertionError(f"imConfigure 返回设置未生效: {im_cfg!r}")

    # imRefresh
    ref_resp = pipe.request("imRefresh", None)
    if ref_resp.get("success") is not True:
        raise AssertionError(f"imRefresh 失败: {ref_resp!r}")
    verify_uia_honest_degradation(ref_resp.get("imMessages") or {})

    # imFocus 对不存在会话应诚实失败（不崩溃）
    focus_resp = pipe.request("imFocus", {"id": "wechat:nonexistent-session"})
    if focus_resp.get("focused") is True:
        raise AssertionError(f"不存在的会话不应返回 focused=True: {focus_resp!r}")

    # imDismiss 清空全部
    dismiss_resp = pipe.request("imDismiss", {"all": True})
    if dismiss_resp.get("success") is not True:
        raise AssertionError(f"imDismiss 失败: {dismiss_resp!r}")

    # 校验 settings.json 已落盘且包含 ImAggregator 字段
    if not settings_path.is_file():
        raise AssertionError(f"settings.json 未落盘: {settings_path}")
    persisted = json.loads(settings_path.read_text(encoding="utf-8"))
    im_persisted = persisted.get("ImAggregator")
    if not isinstance(im_persisted, dict):
        raise TypeError(f"settings.json 缺少 ImAggregator 对象: {persisted!r}")
    for plat in EXPECTED_PLATFORMS:
        if plat not in im_persisted:
            raise AssertionError(f"settings.json ImAggregator 缺少平台字段 {plat!r}")
    if im_persisted.get("uiaReadBody") is not True or im_persisted.get("discord") is not False:
        raise AssertionError(f"settings.json 持久化值不匹配: {im_persisted!r}")


def verify_upgrade_562_flow(pipe: PipeTransport) -> None:
    st = pipe.request("state")
    if st.get("success") is not True:
        raise AssertionError(f"upgrade state 失败: {st!r}")
    im_state = st.get("imMessages") or {}
    im_cfg = im_state.get("settings") or {}
    if im_cfg.get("wechat") is not False or im_cfg.get("dingtalk") is not False:
        raise AssertionError(f"旧版 *MessageHintsEnabled=false 未迁移到 ImAggregator: {im_cfg!r}")
    if im_cfg.get("feishu") is not True or im_cfg.get("qq") is not True or im_cfg.get("discord") is not True:
        raise AssertionError(f"5.6.2 升级补全平台默认值异常: {im_cfg!r}")
    if im_cfg.get("uiaReadBody") is not False:
        raise AssertionError(f"5.6.2 升级后 uiaReadBody 默认应为 false: {im_cfg!r}")
    verify_uia_honest_degradation(im_state)


def verify_corrupted_flow(pipe: PipeTransport, settings_path: Path, expected_sha256: str) -> None:
    st = pipe.request("state")
    if st.get("success") is not True:
        raise AssertionError(f"corrupted 状态下 state 应可正常响应: {st!r}")
    cfg_resp = pipe.request("imConfigure", {"enabled": False, "uiaReadBody": True})
    if cfg_resp.get("success") is not False:
        raise AssertionError(f"损坏 settings.json 下 imConfigure 必须被显式拒绝: {cfg_resp!r}")
    actual_sha256 = sha256_file(settings_path)
    if actual_sha256 != expected_sha256:
        raise AssertionError(f"损坏 settings.json 被篡改: {actual_sha256} != {expected_sha256}")


def launch_island(exe_path: Path, data_dir: Path, pipe_name: str) -> subprocess.Popen[bytes]:
    env = build_isolated_env(data_dir, pipe_name)
    return subprocess.Popen(
        [str(exe_path), "--demo", "--data-dir", str(data_dir)],
        cwd=str(exe_path.parent),
        env=env,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )


def graceful_exit(proc: subprocess.Popen[bytes], pipe: PipeTransport, timeout_s: float = 10.0) -> None:
    try:
        pipe.request("exit", None, timeout_s=5.0)
    except (ConnectionError, TimeoutError, OSError):
        pass
    try:
        code = proc.wait(timeout=timeout_s)
    except subprocess.TimeoutExpired as exc:
        proc.terminate()
        proc.wait(timeout=5.0)
        raise AssertionError(f"LyricIsland.exe 未在 {timeout_s:.1f}s 内响应 exit 优雅退出") from exc
    if code != 0:
        raise AssertionError(f"LyricIsland.exe 退出码非 0: {code}")


def run_live_suite(exe_path: Path) -> list[CaseResult]:
    if os.name != "nt":
        return [CaseResult("windows_environment", False, ["实机 .exe E2E 仅支持在 Windows 环境运行"])]
    if not exe_path.is_file():
        return [CaseResult("binary_exists", False, [f"未找到可执行文件: {exe_path}"])]

    results: list[CaseResult] = []
    temp_root = Path(tempfile.mkdtemp(prefix="dotisle-im-e2e-"))
    try:
        # 1. clean_install + persistence restart
        clean_dir = temp_root / "clean"
        clean_dir.mkdir(parents=True, exist_ok=True)
        pipe1_name = make_test_pipe_name("clean")
        proc = launch_island(exe_path, clean_dir, pipe1_name)
        pipe1 = WindowsNamedPipeClient(pipe1_name)
        try:
            verify_clean_im_flow(pipe1, clean_dir / "settings.json")
            graceful_exit(proc, pipe1)

            # 二次冷启动回读验证持久化
            pipe1b_name = make_test_pipe_name("clean-reload")
            proc2 = launch_island(exe_path, clean_dir, pipe1b_name)
            pipe1b = WindowsNamedPipeClient(pipe1b_name)
            try:
                st2 = pipe1b.request("state")
                im2 = (st2.get("imMessages") or {}).get("settings") or {}
                if im2.get("uiaReadBody") is not True or im2.get("discord") is not False:
                    raise AssertionError(f"二次启动未保留 ImAggregator 配置: {im2!r}")
                graceful_exit(proc2, pipe1b)
            finally:
                if proc2.poll() is None:
                    proc2.terminate()
                    proc2.wait(timeout=5.0)
            results.append(CaseResult("clean_install_and_im_commands", True, ["冷启动、imConfigure/imRefresh/imFocus/imDismiss 与二次重启持久化通过"]))
        except (AssertionError, TypeError, ValueError, OSError, ConnectionError, TimeoutError, json.JSONDecodeError) as exc:
            if proc.poll() is None:
                proc.terminate()
                proc.wait(timeout=5.0)
            results.append(CaseResult("clean_install_and_im_commands", False, [str(exc)]))

        # 2. upgrade_562
        up_dir = temp_root / "upgrade562"
        up_dir.mkdir(parents=True, exist_ok=True)
        (up_dir / "settings.json").write_text(
            json.dumps(build_legacy_562_settings(), ensure_ascii=False), encoding="utf-8"
        )
        pipe2_name = make_test_pipe_name("upgrade562")
        proc_up = launch_island(exe_path, up_dir, pipe2_name)
        pipe2 = WindowsNamedPipeClient(pipe2_name)
        try:
            verify_upgrade_562_flow(pipe2)
            graceful_exit(proc_up, pipe2)
            results.append(CaseResult("upgrade_562_migration", True, ["5.6.2 旧配置升级迁移与默认平台补全通过"]))
        except (AssertionError, TypeError, ValueError, OSError, ConnectionError, TimeoutError, json.JSONDecodeError) as exc:
            if proc_up.poll() is None:
                proc_up.terminate()
                proc_up.wait(timeout=5.0)
            results.append(CaseResult("upgrade_562_migration", False, [str(exc)]))

        # 3. corrupted
        cor_dir = temp_root / "corrupted"
        cor_dir.mkdir(parents=True, exist_ok=True)
        cor_path = cor_dir / "settings.json"
        cor_path.write_bytes(CORRUPTED_SETTINGS_BYTES)
        before_sha = sha256_bytes(CORRUPTED_SETTINGS_BYTES)
        pipe3_name = make_test_pipe_name("corrupted")
        proc_cor = launch_island(exe_path, cor_dir, pipe3_name)
        pipe3 = WindowsNamedPipeClient(pipe3_name)
        try:
            verify_corrupted_flow(pipe3, cor_path, before_sha)
            graceful_exit(proc_cor, pipe3)
            if sha256_file(cor_path) != before_sha:
                raise AssertionError("退出后损坏 settings.json SHA-256 发生变化")
            results.append(CaseResult("corrupted_settings_preservation", True, ["损坏 settings.json 拒绝覆盖且逐字节保留通过"]))
        except (AssertionError, TypeError, ValueError, OSError, ConnectionError, TimeoutError, json.JSONDecodeError) as exc:
            if proc_cor.poll() is None:
                proc_cor.terminate()
                proc_cor.wait(timeout=5.0)
            results.append(CaseResult("corrupted_settings_preservation", False, [str(exc)]))
    finally:
        strict_rmtree(temp_root)

    return results


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="DotIsle 5.6.2 IM 消息聚合与 UIA 正文读取实机 E2E 校验")
    parser.add_argument("--exe", type=Path, required=True, help="LyricIsland.exe 路径")
    args = parser.parse_args(argv)

    results = run_live_suite(args.exe.resolve())
    passed = sum(1 for r in results if r.passed)
    failed = sum(1 for r in results if not r.passed)
    print("=== DotIsle IM 消息聚合与 UIA 实机 E2E 报告 ===")
    for r in results:
        tag = "PASS" if r.passed else "FAIL"
        print(f"[{tag}] {r.name}")
        for d in r.details:
            print(f"       - {d}")
    print(f"汇总: 通过 {passed} 项，失败 {failed} 项")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
