"""DotIsle 6.0.0 统一本地 / CI 验证门禁脚本。

整合四阶段闭环校验，一条命令串联：
1. `unit`：Python 单元测试、Python SDK 单元测试、Node 歌词时间轴单测、Go `-race` 单元测试与短时 Fuzz 烟测、可选 CMake CTest；
2. `e2e`：调用 `tests/qa_process_e2e.py` 执行 `clean_install` / `upgrade` / `corrupted` 三态实机校验；
3. `soak`：针对 `LyricIsland.exe` 执行多轮重复 IPC 稳定性压测，采样进程句柄数与 WorkingSet 内存增长；
4. `cross_ipc`：验证 `LyricIsland.exe` 与独立 Go 进程（`pipeprobe` / `settings-center`）通过隔离命名管道的跨进程双向状态同步。

零偷懒原则：
- 非 Windows 平台或缺失实机二进制时，对 `e2e` / `soak` / `cross_ipc` 显式返回 FAIL，绝不静默跳过；
- 绝不使用 `ignore_errors` 或盲目强制查杀掩盖进程泄漏或退出崩溃。
"""

from __future__ import annotations

import argparse
import ctypes
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Any

TESTS_DIR = Path(__file__).resolve().parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import qa_process_e2e

DEFAULT_SOAK_ROUNDS = 5
DEFAULT_SOAK_OPS_PER_ROUND = 10
DEFAULT_MAX_HANDLE_DELTA = 64
DEFAULT_MAX_MEMORY_MB_DELTA = 32.0
DEFAULT_MAX_GDI_DELTA = 32
DEFAULT_MAX_USER_DELTA = 32
GR_GDIOBJECTS = 0
GR_USEROBJECTS = 1

GO_LINUX_TEST_PACKAGES = [
    "./lyrics",
    "./mailbox",
    "./prefs",
    "./localapi",
    "./consent",
    "./themes",
    "./widgetstudio",
    "./widgetdeck",
    "./cmd/mygo-patch",
]

MIN_GO_FUZZ_TARGETS = 12
_GO_FUZZ_NAME_RE = re.compile(r"^Fuzz[A-Za-z0-9_]+$")


def discover_go_fuzz_targets(
    go_dir: Path,
    go_bin: str,
    *,
    build_flags: list[str] | None = None,
    packages: list[str] | None = None,
    min_targets: int = MIN_GO_FUZZ_TARGETS,
    timeout_s: float = 60.0,
) -> tuple[list[tuple[str, str]], list[str]]:
    """动态发现 Go 模块中全部 Fuzz* 目标（与 tools/ci-templates/ci.yml 保持 1:1 对齐）。"""
    flags = list(build_flags or [])
    errors: list[str] = []

    if packages is None:
        list_pkgs_cmd = [go_bin, "list", *flags, "./..."]
        try:
            proc = subprocess.run(
                list_pkgs_cmd,
                cwd=str(go_dir),
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                timeout=timeout_s,
            )
        except (OSError, subprocess.SubprocessError) as exc:
            return [], [f"动态枚举 Go 包失败 ({' '.join(list_pkgs_cmd)}): {exc}"]
        if proc.returncode != 0:
            detail = (proc.stderr or proc.stdout or "").strip()
            return [], [f"go list 失败 (rc={proc.returncode}): {detail}"]
        pkg_list = [ln.strip() for ln in proc.stdout.splitlines() if ln.strip()]
        if not pkg_list:
            return [], ["go list 未返回任何 Go 包，无法发现 Fuzz 目标"]
    else:
        pkg_list = list(packages)

    discovered: list[tuple[str, str]] = []
    seen: set[tuple[str, str]] = set()
    for pkg in pkg_list:
        list_fuzz_cmd = [go_bin, "test", *flags, "-list", "^Fuzz", pkg]
        try:
            proc = subprocess.run(
                list_fuzz_cmd,
                cwd=str(go_dir),
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                timeout=timeout_s,
            )
        except (OSError, subprocess.SubprocessError) as exc:
            errors.append(f"枚举 Go Fuzz 目标失败 ({pkg}): {exc}")
            continue
        if proc.returncode != 0:
            detail = (proc.stderr or proc.stdout or "").strip()
            errors.append(f"go test -list '^Fuzz' {pkg} 失败 (rc={proc.returncode}): {detail}")
            continue
        for raw_line in proc.stdout.splitlines():
            name = raw_line.strip()
            if _GO_FUZZ_NAME_RE.match(name):
                pair = (pkg, name)
                if pair not in seen:
                    seen.add(pair)
                    discovered.append(pair)

    if len(discovered) < min_targets:
        errors.append(
            f"动态发现的 Go Fuzz 目标数不足: 实际 {len(discovered)} < 最低要求 {min_targets}"
        )
    return discovered, errors


@dataclass(frozen=True)
class SoakSample:
    round_index: int
    handle_count: int
    working_set_bytes: int
    alive: bool
    rpc_ok: bool
    gdi_objects: int = 0
    user_objects: int = 0


def evaluate_soak_samples(
    samples: list[SoakSample],
    max_handle_delta: int = DEFAULT_MAX_HANDLE_DELTA,
    max_memory_mb_delta: float = DEFAULT_MAX_MEMORY_MB_DELTA,
    max_gdi_delta: int = DEFAULT_MAX_GDI_DELTA,
    max_user_delta: int = DEFAULT_MAX_USER_DELTA,
) -> dict[str, Any]:
    """评估 Soak 采样序列的句柄增长、内存增长、GDI/USER 对象增长与存活/RPC 稳定性。"""
    errors: list[str] = []
    if len(samples) < 2:
        errors.append(f"Soak 采样点不足（至少需要 2 个，当前 {len(samples)} 个）")
        return {
            "ok": False,
            "rounds": len(samples),
            "handle_delta": 0,
            "memory_mb_delta": 0.0,
            "gdi_delta": 0,
            "user_delta": 0,
            "errors": errors,
        }

    for sample in samples:
        if not sample.alive:
            errors.append(f"第 {sample.round_index} 轮采样时进程已异常退出")
        if not sample.rpc_ok:
            errors.append(f"第 {sample.round_index} 轮 IPC 请求失败")
        if sample.handle_count < 0:
            errors.append(f"第 {sample.round_index} 轮句柄数无效: {sample.handle_count}")
        if sample.working_set_bytes < 0:
            errors.append(f"第 {sample.round_index} 轮内存值无效: {sample.working_set_bytes}")
        if sample.gdi_objects < 0:
            errors.append(f"第 {sample.round_index} 轮 GDI 对象数无效: {sample.gdi_objects}")
        if sample.user_objects < 0:
            errors.append(f"第 {sample.round_index} 轮 USER 对象数无效: {sample.user_objects}")

    base = samples[0]
    peak_handles = max(s.handle_count for s in samples)
    peak_ws = max(s.working_set_bytes for s in samples)
    peak_gdi = max(s.gdi_objects for s in samples)
    peak_user = max(s.user_objects for s in samples)
    handle_delta = peak_handles - base.handle_count
    memory_mb_delta = (peak_ws - base.working_set_bytes) / (1024.0 * 1024.0)
    gdi_delta = peak_gdi - base.gdi_objects
    user_delta = peak_user - base.user_objects

    if handle_delta > max_handle_delta:
        errors.append(
            f"句柄数增长超限: delta={handle_delta} (base={base.handle_count}, peak={peak_handles}, limit={max_handle_delta})"
        )
    if memory_mb_delta > max_memory_mb_delta:
        errors.append(
            f"WorkingSet 内存增长超限: delta={memory_mb_delta:.2f} MiB (limit={max_memory_mb_delta:.2f} MiB)"
        )
    if gdi_delta > max_gdi_delta:
        errors.append(
            f"GDI 对象数增长超限: delta={gdi_delta} (base={base.gdi_objects}, peak={peak_gdi}, limit={max_gdi_delta})"
        )
    if user_delta > max_user_delta:
        errors.append(
            f"USER 对象数增长超限: delta={user_delta} (base={base.user_objects}, peak={peak_user}, limit={max_user_delta})"
        )

    return {
        "ok": len(errors) == 0,
        "rounds": len(samples) - 1,
        "baseline_handles": base.handle_count,
        "peak_handles": peak_handles,
        "handle_delta": handle_delta,
        "baseline_memory_mb": round(base.working_set_bytes / (1024.0 * 1024.0), 2),
        "peak_memory_mb": round(peak_ws / (1024.0 * 1024.0), 2),
        "memory_mb_delta": round(memory_mb_delta, 2),
        "baseline_gdi_objects": base.gdi_objects,
        "peak_gdi_objects": peak_gdi,
        "gdi_delta": gdi_delta,
        "baseline_user_objects": base.user_objects,
        "peak_user_objects": peak_user,
        "user_delta": user_delta,
        "errors": errors,
    }


def sample_windows_process_metrics(pid: int) -> tuple[int, int, int, int]:
    """在真实 Windows 上读取目标进程的句柄数、WorkingSetSize（字节）、GDI 对象数与 USER 对象数。"""
    if os.name != "nt":
        raise RuntimeError("sample_windows_process_metrics 仅支持在 Windows 上执行")

    class ProcessMemoryCounters(ctypes.Structure):
        _fields_ = [
            ("cb", ctypes.c_uint32),
            ("PageFaultCount", ctypes.c_uint32),
            ("PeakWorkingSetSize", ctypes.c_size_t),
            ("WorkingSetSize", ctypes.c_size_t),
            ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
            ("QuotaPagedPoolUsage", ctypes.c_size_t),
            ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
            ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
            ("PagefileUsage", ctypes.c_size_t),
            ("PeakPagefileUsage", ctypes.c_size_t),
        ]

    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    psapi = ctypes.WinDLL("psapi", use_last_error=True)
    user32 = ctypes.WinDLL("user32", use_last_error=True)

    process_query_limited_info = 0x1000
    process_vm_read = 0x0010

    kernel32.OpenProcess.argtypes = [ctypes.c_uint32, ctypes.c_int, ctypes.c_uint32]
    kernel32.OpenProcess.restype = ctypes.c_void_p
    kernel32.GetProcessHandleCount.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint32)]
    kernel32.GetProcessHandleCount.restype = ctypes.c_int
    kernel32.CloseHandle.argtypes = [ctypes.c_void_p]
    kernel32.CloseHandle.restype = ctypes.c_int

    psapi.GetProcessMemoryInfo.argtypes = [
        ctypes.c_void_p,
        ctypes.POINTER(ProcessMemoryCounters),
        ctypes.c_uint32,
    ]
    psapi.GetProcessMemoryInfo.restype = ctypes.c_int

    user32.GetGuiResources.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
    user32.GetGuiResources.restype = ctypes.c_uint32

    handle = kernel32.OpenProcess(process_query_limited_info | process_vm_read, 0, pid)
    if not handle:
        raise OSError(f"OpenProcess 失败 (pid={pid}, err={ctypes.get_last_error()})")
    try:
        h_count = ctypes.c_uint32(0)
        if not kernel32.GetProcessHandleCount(handle, ctypes.byref(h_count)):
            raise OSError(f"GetProcessHandleCount 失败 (pid={pid}, err={ctypes.get_last_error()})")

        counters = ProcessMemoryCounters()
        counters.cb = ctypes.sizeof(ProcessMemoryCounters)
        if not psapi.GetProcessMemoryInfo(handle, ctypes.byref(counters), counters.cb):
            raise OSError(f"GetProcessMemoryInfo 失败 (pid={pid}, err={ctypes.get_last_error()})")

        ctypes.set_last_error(0)
        gdi_count = int(user32.GetGuiResources(handle, GR_GDIOBJECTS))
        gdi_err = ctypes.get_last_error()
        if gdi_count == 0 and gdi_err != 0:
            raise OSError(f"GetGuiResources(GR_GDIOBJECTS) 失败 (pid={pid}, err={gdi_err})")

        ctypes.set_last_error(0)
        user_count = int(user32.GetGuiResources(handle, GR_USEROBJECTS))
        user_err = ctypes.get_last_error()
        if user_count == 0 and user_err != 0:
            raise OSError(f"GetGuiResources(GR_USEROBJECTS) 失败 (pid={pid}, err={user_err})")

        return int(h_count.value), int(counters.WorkingSetSize), gdi_count, user_count
    finally:
        kernel32.CloseHandle(handle)


def verify_cross_process_sync_contract(
    island_client: qa_process_e2e.PipeTransport,
    peer_client: qa_process_e2e.PipeTransport,
    settings_path: Path,
    result: qa_process_e2e.ScenarioResult,
) -> None:
    """跨进程 IPC 双向同步契约校验（可被实机与跨平台单元测试复用）。"""
    peer_ping = peer_client.request("ping")
    result.record("cross_ipc: 对端进程 ping 成功", peer_ping.get("success") is True, str(peer_ping)[:120])

    peer_upd1 = peer_client.request("update", {"key": "CompactWidth", "value": 350})
    result.record("cross_ipc: 对端写入 CompactWidth=350", peer_upd1.get("success") is True, str(peer_upd1)[:120])

    peer_upd2 = peer_client.request("update", {"key": "SettingsTheme", "value": "Dark"})
    result.record("cross_ipc: 对端写入 SettingsTheme=Dark", peer_upd2.get("success") is True, str(peer_upd2)[:120])

    island_state = island_client.request("state")
    cfg = island_state.get("settings") or {}
    result.record(
        "cross_ipc: 主进程 state 立即同步 CompactWidth=350",
        island_state.get("success") is True and float(cfg.get("CompactWidth", -1)) == 350.0,
        f"got={cfg.get('CompactWidth')!r}",
    )
    result.record(
        "cross_ipc: 主进程 state 立即同步 SettingsTheme=Dark",
        cfg.get("SettingsTheme") == "Dark",
        f"got={cfg.get('SettingsTheme')!r}",
    )

    if settings_path.is_file():
        disk = json.loads(settings_path.read_text(encoding="utf-8"))
        result.record(
            "cross_ipc: 落盘 settings.json 与跨进程写入一致",
            float(disk.get("CompactWidth", -1)) == 350.0 and disk.get("SettingsTheme") == "Dark",
            f"disk_width={disk.get('CompactWidth')!r} disk_theme={disk.get('SettingsTheme')!r}",
        )
    else:
        result.record("cross_ipc: 落盘 settings.json 存在", False, str(settings_path))

    island_upd = island_client.request("update", {"key": "CompactWidth", "value": 300})
    result.record("cross_ipc: 主进程回写 CompactWidth=300", island_upd.get("success") is True, str(island_upd)[:120])

    peer_state = peer_client.request("state")
    peer_cfg = peer_state.get("settings") or {}
    result.record(
        "cross_ipc: 对端进程 state 立即观测主进程回写 CompactWidth=300",
        peer_state.get("success") is True and float(peer_cfg.get("CompactWidth", -1)) == 300.0,
        f"got={peer_cfg.get('CompactWidth')!r}",
    )


class GoPipeProbeTransport:
    """通过独立 Go `pipeprobe` 子进程调用隔离命名管道，验证真实跨进程 IPC。"""

    def __init__(self, go_dir: Path, pipe_name: str, data_dir: Path, probe_exe: Path | None = None) -> None:
        self.go_dir = go_dir
        self.pipe_name = pipe_name
        self.data_dir = data_dir
        self.probe_exe = probe_exe

    def request(self, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]:
        env = qa_process_e2e.build_isolated_env(self.data_dir, self.pipe_name)
        if self.probe_exe is not None and self.probe_exe.is_file():
            cmd = [str(self.probe_exe), "-pipe", self.pipe_name, "-cmd", command]
        else:
            cmd = ["go", "run", "./cmd/pipeprobe", "-pipe", self.pipe_name, "-cmd", command]
        if value is not None:
            cmd.extend(["-value", json.dumps(value, ensure_ascii=False)])
        proc = subprocess.run(
            cmd,
            cwd=str(self.go_dir),
            env=env,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout_s + 10.0,
            check=False,
        )
        if proc.returncode != 0:
            raise RuntimeError(f"pipeprobe 执行失败 (rc={proc.returncode}): {proc.stderr.strip() or proc.stdout.strip()}")
        text = proc.stdout.strip()
        if not text:
            raise RuntimeError("pipeprobe 未输出任何 JSON 响应")
        last_line = text.splitlines()[-1]
        parsed = json.loads(last_line)
        if not isinstance(parsed, dict):
            raise TypeError(f"pipeprobe 输出非 JSON 对象: {parsed!r}")
        return parsed


def _run_subprocess_step(
    name: str,
    cmd: list[str],
    cwd: Path,
    timeout_s: float = 300.0,
    env: dict[str, str] | None = None,
) -> dict[str, Any]:
    start = time.monotonic()
    try:
        proc = subprocess.run(
            cmd,
            cwd=str(cwd),
            env=env,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout_s,
            check=False,
        )
        duration = round(time.monotonic() - start, 2)
        tail = (proc.stderr.strip() or proc.stdout.strip())[-600:]
        return {
            "name": name,
            "ok": proc.returncode == 0,
            "returncode": proc.returncode,
            "duration_s": duration,
            "detail": tail if proc.returncode != 0 else "ok",
        }
    except (OSError, subprocess.SubprocessError) as exc:
        return {
            "name": name,
            "ok": False,
            "returncode": -1,
            "duration_s": round(time.monotonic() - start, 2),
            "detail": str(exc),
        }


def run_unit_stage(
    repo_root: Path,
    build_dir: Path | None = None,
    skip_fuzz: bool = False,
) -> dict[str, Any]:
    steps: list[dict[str, Any]] = []
    errors: list[str] = []

    # 1. Python 单元测试（与 ci.yml 对齐，排除需要预编译 C++ 测试可执行文件的 4 个原生 E2E 模块）
    excluded_native_e2e = {
        "test_ai_session_hooks_e2e.py",
        "test_config_migration_e2e.py",
        "test_devices_hotplug_e2e.py",
        "test_media_polling_e2e.py",
    }
    py_modules = sorted(
        f"tests.{p.stem}"
        for p in (repo_root / "tests").glob("test_*.py")
        if p.name not in excluded_native_e2e
    )
    py_cmd = [sys.executable, "-m", "unittest", *py_modules, "-v"]
    py_step = _run_subprocess_step(
        "python-unittest",
        py_cmd,
        cwd=repo_root,
        timeout_s=300.0,
    )
    steps.append(py_step)

    # 1.1 Python SDK 单元测试（通过 PYTHONPATH=sdk/python 执行 sdk/python/tests）
    sdk_python_dir = repo_root / "sdk" / "python"
    sdk_env = dict(os.environ)
    existing_pythonpath = sdk_env.get("PYTHONPATH", "")
    sdk_env["PYTHONPATH"] = (
        f"{sdk_python_dir}{os.pathsep}{existing_pythonpath}" if existing_pythonpath else str(sdk_python_dir)
    )
    sdk_cmd = [
        sys.executable,
        "-m",
        "unittest",
        "discover",
        "-s",
        "sdk/python/tests",
        "-p",
        "test_*.py",
        "-v",
    ]
    steps.append(
        _run_subprocess_step(
            "python-sdk-unittest",
            sdk_cmd,
            cwd=repo_root,
            timeout_s=120.0,
            env=sdk_env,
        )
    )

    # 1.2 Node 歌词时间轴单测（测试文件存在时强制校验 node 可用，缺失时明确报错不静默跳过）
    netease_timeline_test = repo_root / "tests" / "netease-timeline.test.cjs"
    if netease_timeline_test.is_file():
        node_bin = shutil.which("node")
        if node_bin is None:
            errors.append("未找到 node 可执行文件，无法执行 tests/netease-timeline.test.cjs 歌词时间轴单测")
        else:
            steps.append(
                _run_subprocess_step(
                    "node-netease-timeline-test",
                    [node_bin, "--test", "tests/netease-timeline.test.cjs"],
                    cwd=repo_root,
                    timeout_s=120.0,
                )
            )

    # 2. Go 单元测试与短时 Fuzz 烟测
    go_dir = repo_root / "Go" / "settings-center"
    go_bin = shutil.which("go")
    if go_bin is None:
        errors.append("未找到 go 可执行文件，无法执行 Go 单元测试与 Fuzz 烟测")
    else:
        if os.name == "nt":
            with tempfile.TemporaryDirectory(prefix="dotisle-go-mod-") as mod_tmp:
                mod_file = Path(mod_tmp) / "center.mod"
                patch_step = _run_subprocess_step(
                    "go-mygo-patch",
                    [go_bin, "run", "./cmd/mygo-patch", "-out", str(mod_file)],
                    cwd=go_dir,
                    timeout_s=120.0,
                )
                steps.append(patch_step)
                if patch_step["ok"]:
                    win_flags = [f"-modfile={mod_file}", "-tags=dotisle_mygo_fontfile"]
                    go_cmd = [go_bin, "test", *win_flags, "-count=1", "./..."]
                    steps.append(_run_subprocess_step("go-unit-tests", go_cmd, cwd=go_dir, timeout_s=240.0))
                    if not skip_fuzz:
                        fuzz_targets, fuzz_errs = discover_go_fuzz_targets(
                            go_dir,
                            go_bin,
                            build_flags=win_flags,
                            packages=None,
                        )
                        errors.extend(fuzz_errs)
                        for pkg, target in fuzz_targets:
                            steps.append(
                                _run_subprocess_step(
                                    f"go-fuzz-{target}",
                                    [go_bin, "test", *win_flags, "-run=^$", f"-fuzz=^{target}$", "-fuzztime=1s", pkg],
                                    cwd=go_dir,
                                    timeout_s=90.0,
                                )
                            )
        else:
            go_cmd = [go_bin, "test", "-count=1", "-race", *GO_LINUX_TEST_PACKAGES]
            steps.append(_run_subprocess_step("go-unit-tests", go_cmd, cwd=go_dir, timeout_s=240.0))
            if not skip_fuzz:
                fuzz_targets, fuzz_errs = discover_go_fuzz_targets(
                    go_dir,
                    go_bin,
                    packages=GO_LINUX_TEST_PACKAGES,
                )
                errors.extend(fuzz_errs)
                for pkg, target in fuzz_targets:
                    steps.append(
                        _run_subprocess_step(
                            f"go-fuzz-{target}",
                            [go_bin, "test", "-run=^$", f"-fuzz=^{target}$", "-fuzztime=1s", pkg],
                            cwd=go_dir,
                            timeout_s=90.0,
                        )
                    )

    # 3. 可选 CMake CTest
    if build_dir is not None:
        if not build_dir.is_dir():
            errors.append(f"指定的 CMake 构建目录不存在: {build_dir}")
        else:
            ctest_cmd = ["ctest", "--test-dir", str(build_dir), "--output-on-failure"]
            if os.name == "nt":
                ctest_cmd.extend(["-C", "Release"])
            steps.append(_run_subprocess_step("cpp-ctest", ctest_cmd, cwd=repo_root, timeout_s=240.0))

    ok = all(s["ok"] for s in steps) and len(errors) == 0
    return {"ok": ok, "steps": steps, "errors": errors}


def run_soak_stage(
    runtime_dir: Path | None,
    rounds: int = DEFAULT_SOAK_ROUNDS,
    ops_per_round: int = DEFAULT_SOAK_OPS_PER_ROUND,
    max_handle_delta: int = DEFAULT_MAX_HANDLE_DELTA,
    max_memory_mb_delta: float = DEFAULT_MAX_MEMORY_MB_DELTA,
    max_gdi_delta: int = DEFAULT_MAX_GDI_DELTA,
    max_user_delta: int = DEFAULT_MAX_USER_DELTA,
) -> dict[str, Any]:
    if os.name != "nt":
        return {
            "ok": False,
            "errors": [f"Soak 稳定性压测仅支持在 Windows 上执行（当前平台: {sys.platform}），拒绝静默跳过"],
        }
    if runtime_dir is None:
        return {"ok": False, "errors": ["缺少 --runtime 参数，无法定位 LyricIsland.exe"]}
    exe = runtime_dir / "LyricIsland.exe"
    if not exe.is_file() or not (runtime_dir / "dotisle_core.dll").is_file():
        return {"ok": False, "errors": [f"运行时目录缺少 LyricIsland.exe 或 dotisle_core.dll: {runtime_dir}"]}

    work_root = Path(tempfile.mkdtemp(prefix="dotisle-soak-"))
    data_dir = work_root / "soak-data"
    pipe_name = qa_process_e2e.make_test_pipe_name("soak")
    proc = qa_process_e2e.ManagedIslandProcess(exe, data_dir, pipe_name)
    samples: list[SoakSample] = []
    errors: list[str] = []

    try:
        proc.start()
        assert proc.proc is not None
        # IPC may be ready before D3D and the first swap chain. Compare like-for-like
        # frames so one-time device initialization does not count as per-round drift.
        deadline = time.monotonic() + 10.0
        warmup = proc.client.request("state")
        while not warmup.get("renderFrames"):
            if time.monotonic() >= deadline:
                raise TimeoutError("Soak 预热期间未完成首帧渲染")
            time.sleep(0.05)
            warmup = proc.client.request("state")
        h0, ws0, gdi0, user0 = sample_windows_process_metrics(proc.proc.pid)
        samples.append(
            SoakSample(
                round_index=0,
                handle_count=h0,
                working_set_bytes=ws0,
                alive=proc.proc.poll() is None,
                rpc_ok=warmup.get("success") is True,
                gdi_objects=gdi0,
                user_objects=user0,
            )
        )

        for r in range(1, max(1, rounds) + 1):
            round_ok = True
            for op in range(max(1, ops_per_round)):
                width = 280 if (op % 2 == 0) else 320
                theme = "Dark" if (r % 2 == 0) else "Light"
                rep_ping = proc.client.request("ping")
                rep_upd1 = proc.client.request("update", {"key": "CompactWidth", "value": width})
                rep_upd2 = proc.client.request("update", {"key": "SettingsTheme", "value": theme})
                rep_state = proc.client.request("state")
                if not (
                    rep_ping.get("success") is True
                    and rep_upd1.get("success") is True
                    and rep_upd2.get("success") is True
                    and rep_state.get("success") is True
                ):
                    round_ok = False
                    break
            alive = proc.proc.poll() is None
            handles, ws, gdi, user = (
                sample_windows_process_metrics(proc.proc.pid) if alive else (-1, -1, -1, -1)
            )
            samples.append(
                SoakSample(
                    round_index=r,
                    handle_count=handles,
                    working_set_bytes=ws,
                    alive=alive,
                    rpc_ok=round_ok,
                    gdi_objects=gdi,
                    user_objects=user,
                )
            )

        ok_stop, stop_detail = proc.graceful_stop()
        if not ok_stop:
            errors.append(f"Soak 结束后优雅退出失败: {stop_detail}")
    except (OSError, TimeoutError, ValueError, TypeError, RuntimeError, subprocess.SubprocessError) as exc:
        proc._force_reap_after_failure()
        errors.append(str(exc))
    finally:
        try:
            qa_process_e2e.strict_rmtree(work_root)
        except (OSError, RuntimeError) as exc:
            errors.append(str(exc))

    analysis = evaluate_soak_samples(
        samples,
        max_handle_delta=max_handle_delta,
        max_memory_mb_delta=max_memory_mb_delta,
        max_gdi_delta=max_gdi_delta,
        max_user_delta=max_user_delta,
    )
    analysis["errors"] = list(analysis["errors"]) + errors
    analysis["ok"] = analysis["ok"] and len(errors) == 0
    return analysis


def run_cross_ipc_stage(
    repo_root: Path,
    runtime_dir: Path | None,
) -> dict[str, Any]:
    if os.name != "nt":
        return {
            "ok": False,
            "errors": [f"跨进程 IPC 联调仅支持在 Windows 上执行（当前平台: {sys.platform}），拒绝静默跳过"],
        }
    if runtime_dir is None:
        return {"ok": False, "errors": ["缺少 --runtime 参数，无法定位 LyricIsland.exe"]}
    exe = runtime_dir / "LyricIsland.exe"
    if not exe.is_file() or not (runtime_dir / "dotisle_core.dll").is_file():
        return {"ok": False, "errors": [f"运行时目录缺少 LyricIsland.exe 或 dotisle_core.dll: {runtime_dir}"]}

    go_dir = repo_root / "Go" / "settings-center"
    work_root = Path(tempfile.mkdtemp(prefix="dotisle-cross-ipc-"))
    data_dir = work_root / "cross-data"
    pipe_name = qa_process_e2e.make_test_pipe_name("crossipc")
    proc = qa_process_e2e.ManagedIslandProcess(exe, data_dir, pipe_name)
    res = qa_process_e2e.ScenarioResult(scenario="cross_ipc", passed=True)
    errors: list[str] = []

    try:
        # 优先预编译 pipeprobe.exe，避免每次请求重复 go run 编译开销
        probe_exe = work_root / "pipeprobe.exe"
        go_bin = shutil.which("go")
        if go_bin is None:
            raise RuntimeError("未找到 go 可执行文件，无法构建跨进程 IPC 对端 pipeprobe")
        build_proc = subprocess.run(
            [go_bin, "build", "-o", str(probe_exe), "./cmd/pipeprobe"],
            cwd=str(go_dir),
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=120.0,
            check=False,
        )
        if build_proc.returncode != 0:
            raise RuntimeError(f"编译 pipeprobe.exe 失败: {build_proc.stderr.strip() or build_proc.stdout.strip()}")

        proc.start()
        peer = GoPipeProbeTransport(go_dir=go_dir, pipe_name=pipe_name, data_dir=data_dir, probe_exe=probe_exe)
        verify_cross_process_sync_contract(proc.client, peer, data_dir / "settings.json", res)

        center_exe = runtime_dir / "LyricIsland.Center.exe"
        res.record("cross_ipc: 运行时目录包含 LyricIsland.Center.exe", center_exe.is_file(), str(center_exe))

        ok_stop, stop_detail = proc.graceful_stop()
        res.record("cross_ipc: 联调结束后主进程优雅退出 (exit=0)", ok_stop, stop_detail)
    except (OSError, TimeoutError, ValueError, TypeError, RuntimeError, subprocess.SubprocessError) as exc:
        proc._force_reap_after_failure()
        res.passed = False
        res.error = str(exc)
        errors.append(str(exc))
    finally:
        try:
            qa_process_e2e.strict_rmtree(work_root)
        except (OSError, RuntimeError) as exc:
            res.passed = False
            errors.append(str(exc))

    payload = res.to_dict()
    payload["ok"] = res.passed and len(errors) == 0
    payload["errors"] = errors
    return payload


def run_unified_gate(
    repo_root: Path,
    stages: list[str],
    runtime_dir: Path | None = None,
    build_dir: Path | None = None,
    expected_version: str = qa_process_e2e.EXPECTED_APP_VERSION,
    soak_rounds: int = DEFAULT_SOAK_ROUNDS,
    soak_ops_per_round: int = DEFAULT_SOAK_OPS_PER_ROUND,
    max_handle_delta: int = DEFAULT_MAX_HANDLE_DELTA,
    max_memory_mb_delta: float = DEFAULT_MAX_MEMORY_MB_DELTA,
    max_gdi_delta: int = DEFAULT_MAX_GDI_DELTA,
    max_user_delta: int = DEFAULT_MAX_USER_DELTA,
    skip_fuzz: bool = False,
) -> dict[str, Any]:
    report: dict[str, Any] = {
        "ok": False,
        "platform": sys.platform,
        "repo_root": str(repo_root),
        "runtime_dir": str(runtime_dir) if runtime_dir is not None else None,
        "stages": {},
        "errors": [],
    }

    for stage in stages:
        if stage == "unit":
            report["stages"]["unit"] = run_unit_stage(
                repo_root=repo_root,
                build_dir=build_dir,
                skip_fuzz=skip_fuzz,
            )
        elif stage == "e2e":
            if runtime_dir is None:
                report["stages"]["e2e"] = {
                    "ok": False,
                    "errors": ["缺少 --runtime 参数，无法执行实机三态 E2E"],
                }
            else:
                report["stages"]["e2e"] = qa_process_e2e.run_process_e2e_suite(
                    runtime_dir / "LyricIsland.exe",
                    expected_version=expected_version,
                )
        elif stage == "soak":
            report["stages"]["soak"] = run_soak_stage(
                runtime_dir=runtime_dir,
                rounds=soak_rounds,
                ops_per_round=soak_ops_per_round,
                max_handle_delta=max_handle_delta,
                max_memory_mb_delta=max_memory_mb_delta,
                max_gdi_delta=max_gdi_delta,
                max_user_delta=max_user_delta,
            )
        elif stage == "cross_ipc":
            report["stages"]["cross_ipc"] = run_cross_ipc_stage(
                repo_root=repo_root,
                runtime_dir=runtime_dir,
            )
        else:
            report["errors"].append(f"未知阶段: {stage}")

    report["ok"] = (
        len(report["errors"]) == 0
        and len(report["stages"]) > 0
        and all(bool(item.get("ok")) for item in report["stages"].values())
    )
    return report


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="DotIsle 6.0.0 统一本地 / CI 验证门禁")
    parser.add_argument(
        "--stages",
        nargs="+",
        choices=["unit", "e2e", "soak", "cross_ipc"],
        default=["unit"],
        help="要执行的验证阶段列表",
    )
    parser.add_argument(
        "--repo",
        type=Path,
        default=Path(__file__).resolve().parent.parent,
        help="仓库根目录路径",
    )
    parser.add_argument("--runtime", type=Path, help="已构建运行时目录（含 LyricIsland.exe 与 dotisle_core.dll）")
    parser.add_argument("--build-dir", type=Path, help="可选 CMake 构建目录（用于 unit 阶段执行 CTest）")
    parser.add_argument(
        "--expected-version",
        default=qa_process_e2e.EXPECTED_APP_VERSION,
        help=f"期望版本号（默认 {qa_process_e2e.EXPECTED_APP_VERSION}）",
    )
    parser.add_argument("--soak-rounds", type=int, default=DEFAULT_SOAK_ROUNDS, help="Soak 压测轮数")
    parser.add_argument(
        "--soak-ops-per-round",
        type=int,
        default=DEFAULT_SOAK_OPS_PER_ROUND,
        help="Soak 每轮 IPC 操作次数",
    )
    parser.add_argument(
        "--max-handle-delta",
        type=int,
        default=DEFAULT_MAX_HANDLE_DELTA,
        help="Soak 允许的最大句柄数增长阈值",
    )
    parser.add_argument(
        "--max-memory-mb-delta",
        type=float,
        default=DEFAULT_MAX_MEMORY_MB_DELTA,
        help="Soak 允许的最大 WorkingSet 内存增长阈值（MiB）",
    )
    parser.add_argument(
        "--max-gdi-delta",
        type=int,
        default=DEFAULT_MAX_GDI_DELTA,
        help="Soak 允许的最大 GDI 对象数增长阈值",
    )
    parser.add_argument(
        "--max-user-delta",
        type=int,
        default=DEFAULT_MAX_USER_DELTA,
        help="Soak 允许的最大 USER 对象数增长阈值",
    )
    parser.add_argument("--skip-fuzz", action="store_true", help="跳过 Go 短时 Fuzz 烟测")
    parser.add_argument("--report", type=Path, help="输出 JSON 汇总报告路径")
    return parser


def print_summary(report: dict[str, Any]) -> None:
    print("=== DotIsle 统一验证门禁报告 ===")
    for err in report.get("errors", []):
        print(f"[FAIL] 全局错误: {err}")
    passed_stages = 0
    failed_stages = 0
    for name, data in report.get("stages", {}).items():
        ok = bool(data.get("ok"))
        if ok:
            passed_stages += 1
        else:
            failed_stages += 1
        print(f"[{'PASS' if ok else 'FAIL'}] 阶段: {name}")
        for err in data.get("errors", []):
            print(f"       错误: {err}")
    print(f"汇总: 通过 {passed_stages} 项，失败 {failed_stages} 项")
    print(f"最终结论: {'PASS' if report.get('ok') else 'FAIL'}")


def main(argv: list[str] | None = None) -> int:
    args = build_arg_parser().parse_args(argv)
    report = run_unified_gate(
        repo_root=args.repo.resolve(),
        stages=args.stages,
        runtime_dir=args.runtime.resolve() if args.runtime else None,
        build_dir=args.build_dir.resolve() if args.build_dir else None,
        expected_version=args.expected_version,
        soak_rounds=args.soak_rounds,
        soak_ops_per_round=args.soak_ops_per_round,
        max_handle_delta=args.max_handle_delta,
        max_memory_mb_delta=args.max_memory_mb_delta,
        max_gdi_delta=args.max_gdi_delta,
        max_user_delta=args.max_user_delta,
        skip_fuzz=args.skip_fuzz,
    )
    print_summary(report)
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
