"""DotIsle P1 IPC 状态快照分域缓存与异步遥测/IO 跨平台 3-step 验证测试套件。

覆盖维度：
1. 纯 C++23 核心头文件（ipc_snapshot_cache.h / async_telemetry.h）零 Win32 依赖静态校验；
2. Win32 壳层（model.h / model.cpp / settings.cpp / tasks.cpp / rules.cpp / focus.cpp /
   notifications.cpp / ai_quota.cpp）缓存接入与热路径去同步阻塞结构校验；
3. 编译并运行纯 C++23 单元与高并发压力测试（Linux 下启用 ASan+UBSan，若存在
   x86_64-w64-mingw32-g++ 同步执行 Win32 交叉编译验证）。
"""

from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
SRC_DIR = REPO_ROOT / "Cpp" / "island-core" / "src"
CPP_TEST = REPO_ROOT / "Cpp" / "island-core" / "tests" / "ipc_snapshot_async_telemetry_test.cpp"

CACHE_HEADER = SRC_DIR / "ipc_snapshot_cache.h"
ASYNC_HEADER = SRC_DIR / "async_telemetry.h"
MODEL_H = SRC_DIR / "model.h"
MODEL_CPP = SRC_DIR / "model.cpp"
SETTINGS_CPP = SRC_DIR / "settings.cpp"
AI_QUOTA_CPP = SRC_DIR / "ai_quota.cpp"


class TestIpcSnapshotAndAsyncTelemetry(unittest.TestCase):
    def test_pure_cpp23_headers_have_zero_win32_dependencies(self) -> None:
        win32_re = re.compile(r"#\s*include\s*<\s*(windows|winrt|wincodec|pdh|cfgmgr32|bluetoothapis|objbase)", re.IGNORECASE)
        for header in (CACHE_HEADER, ASYNC_HEADER):
            self.assertTrue(header.is_file(), f"缺少纯 C++23 核心头文件: {header}")
            text = header.read_text(encoding="utf-8")
            self.assertIsNone(win32_re.search(text), f"{header.name} 不应包含任何 Win32/WinRT 头文件")

    def test_win32_shell_removes_sync_hotpath_blockers(self) -> None:
        model_cpp = MODEL_CPP.read_text(encoding="utf-8")
        settings_cpp = SETTINGS_CPP.read_text(encoding="utf-8")
        ai_quota_cpp = AI_QUOTA_CPP.read_text(encoding="utf-8")

        # Model::snapshot 与 Model::tick 不再同步调用 metrics.sample / queryWirelessBatteries / saveCoverPreviewPng
        snapshot_idx = model_cpp.index("void Model::snapshot(const Object& state)")
        session_idx = model_cpp.index("void Model::session(", snapshot_idx)
        snapshot_body = model_cpp[snapshot_idx:session_idx]
        self.assertNotIn("metrics.sample(", snapshot_body, "Model::snapshot 不得同步调用 metrics.sample")
        self.assertNotIn("saveCoverPreviewPng(", snapshot_body, "Model::snapshot 不得同步写入 PNG")
        self.assertNotIn("desktopVolume.apply(", snapshot_body, "Model::snapshot 不得同步调用 COM Volume::apply")
        self.assertNotIn("std::filesystem::is_regular_file(center)", snapshot_body, "Model::snapshot 不得每 90ms 同步 stat center")
        self.assertNotIn("RegGetValueW(", snapshot_body, "Model::snapshot 不得每 90ms 同步读注册表")

        tick_idx = model_cpp.index("void Model::tick()")
        tick_body = model_cpp[tick_idx:]
        self.assertNotIn("metrics.sample(", tick_body, "Model::tick 不得同步调用 metrics.sample")
        self.assertNotIn("queryWirelessBatteries()", tick_body, "Model::tick 不得同步调用 queryWirelessBatteries")

        # 顶层 state 响应缓存与 AiQuota 静态 catalog 缓存已接入
        self.assertIn("ResponseCache<ipc_cache::StateResponseKey>", settings_cpp)
        self.assertIn("cachedCatalog", ai_quota_cpp)

    def test_hotpath_removes_focus_roundtrip_desktop_dll_stat_and_literal_parse(self) -> None:
        cache_header = CACHE_HEADER.read_text(encoding="utf-8")
        model_h = MODEL_H.read_text(encoding="utf-8")
        model_cpp = MODEL_CPP.read_text(encoding="utf-8")
        settings_cpp = SETTINGS_CPP.read_text(encoding="utf-8")

        # 1. 纯 C++23 头文件包含 VersionedCacheGuard 与 FocusTimersCacheKey
        self.assertIn("class VersionedCacheGuard", cache_header)
        self.assertIn("struct FocusTimersCacheKey", cache_header)
        self.assertIn("TimedValueCache<bool> desktopDllCache{5000}", model_h)
        self.assertIn("VersionedCacheGuard<ipc_cache::FocusTimersCacheKey> focusTimersCacheGuard", model_h)

        # 2. Model::snapshot() 不再无条件执行 Array::Parse(focus.list().Stringify())，且无字面量 Object::Parse(LR"...")
        snapshot_idx = model_cpp.index("void Model::snapshot(const Object& state)")
        session_idx = model_cpp.index("void Model::session(", snapshot_idx)
        snapshot_body = model_cpp[snapshot_idx:session_idx]
        self.assertNotIn("Array::Parse(focus.list().Stringify())", snapshot_body,
                         "Model::snapshot 不得无条件往返解析 focus.list()")
        self.assertIn("if (focusProbeSuffix.empty())", snapshot_body,
                      "focusProbeSuffix 为空时必须直接复用 focus.list()")
        self.assertIn('state.SetNamedValue(L"timers", focus.list());', snapshot_body)
        self.assertIn("focusTimersCacheGuard.tryHit(", snapshot_body)
        self.assertNotIn('Object::Parse(LR"', snapshot_body,
                         "Model::snapshot 热路径不得通过 Object::Parse(LR\"...\") 解析固定字面量")

        # 3. Model::refreshDesktopWidgetError() 不再同步 stat 磁盘，改由 refreshEnvironmentCache 维护 5000ms TTL 缓存
        refresh_err_idx = model_cpp.index("void Model::refreshDesktopWidgetError()")
        init_mod_idx = model_cpp.index("void Model::initializeModules()", refresh_err_idx)
        refresh_err_body = model_cpp[refresh_err_idx:init_mod_idx]
        self.assertNotIn("std::filesystem::is_regular_file", refresh_err_body,
                         "refreshDesktopWidgetError 不得在 90ms 热路径同步 stat 磁盘")
        self.assertIn("desktopDllCache", refresh_err_body)

        env_idx = model_cpp.index("void Model::refreshEnvironmentCache(ULONGLONG now)")
        drain_idx = model_cpp.index("bool Model::drainAsyncResults()", env_idx)
        env_body = model_cpp[env_idx:drain_idx]
        self.assertIn("desktopDllCache.isFresh(now)", env_body)
        self.assertIn("desktopDllCache.update(", env_body)

        mark_idx = model_cpp.index("void Model::markStateChanged()")
        record_idx = model_cpp.index("void Model::recordRuntimeError(", mark_idx)
        mark_body = model_cpp[mark_idx:record_idx]
        self.assertIn("desktopDllCache.invalidate()", mark_body)
        self.assertIn("focusTimersCacheGuard.invalidate()", mark_body)

        # 4. settings.cpp state 热路径不再使用 Object::Parse(LR"...") 构造 musicPreview / lyricFrame
        serve_idx = settings_cpp.index("static void serve(")
        state_idx = settings_cpp.index('if (command!=L"state")')
        state_body = settings_cpp[state_idx:serve_idx]
        self.assertNotIn('Object::Parse(LR"', state_body,
                         "settings.cpp state 热路径不得使用 Object::Parse(LR\"...\")")
        self.assertIn('music.SetNamedValue(L"width", num(404));', state_body)
        self.assertIn('music.SetNamedValue(L"lyricFrame",lyric);', state_body)

    def test_compile_and_run_cpp23_asan_and_mingw_cross_compile(self) -> None:
        if sys.platform.startswith("win"):
            # Windows 上由 MSVC Release + MSVC ASan CTest 负责编译运行该测试
            self.assertTrue(CPP_TEST.is_file())
            return

        compiler = shutil.which("g++") or shutil.which("clang++")
        self.assertIsNotNone(compiler, "Linux 环境必须具备 g++ 或 clang++ 以运行 ASan/UBSan 测试")

        with tempfile.TemporaryDirectory(prefix="dotisle_ipc_async_") as tmp:
            exe_path = Path(tmp) / "ipc_snapshot_async_telemetry_test"
            compile_cmd = [
                compiler,
                "-std=c++23",
                "-O1",
                "-g",
                "-fsanitize=address,undefined",
                "-Wall",
                "-Wextra",
                "-Werror",
                f"-I{SRC_DIR}",
                str(CPP_TEST),
                "-o",
                str(exe_path),
            ]
            c_res = subprocess.run(compile_cmd, capture_output=True, text=True, check=False)
            self.assertEqual(c_res.returncode, 0, f"ASan/UBSan 编译失败:\n{c_res.stderr}")

            env = dict(os.environ)
            env.setdefault("ASAN_OPTIONS", "detect_leaks=1:halt_on_error=1")
            env.setdefault("UBSAN_OPTIONS", "print_stacktrace=1:halt_on_error=1")
            r_res = subprocess.run([str(exe_path)], capture_output=True, text=True, env=env, timeout=60, check=False)
            self.assertEqual(r_res.returncode, 0, f"ASan/UBSan 运行失败:\nSTDOUT:\n{r_res.stdout}\nSTDERR:\n{r_res.stderr}")
            self.assertIn("failed=0", r_res.stdout)

            mingw = shutil.which("x86_64-w64-mingw32-g++-posix") or shutil.which("x86_64-w64-mingw32-g++")
            if mingw:
                win_exe = Path(tmp) / "ipc_snapshot_async_telemetry_test.exe"
                m_cmd = [
                    mingw,
                    "-std=c++23",
                    "-O2",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    f"-I{SRC_DIR}",
                    str(CPP_TEST),
                    "-o",
                    str(win_exe),
                ]
                m_res = subprocess.run(m_cmd, capture_output=True, text=True, check=False)
                self.assertEqual(m_res.returncode, 0, f"MinGW Win32 交叉编译失败:\n{m_res.stderr}")
                self.assertTrue(win_exe.is_file() and win_exe.stat().st_size > 0)


if __name__ == "__main__":
    unittest.main()
