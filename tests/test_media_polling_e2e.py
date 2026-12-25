"""DotIsle 媒体轮询自适应退避、网易云探测门控与窗口辅助泄漏修复跨平台 E2E 测试套件。

覆盖维度：
1. 纯 C++23 调度核心头文件（media_polling.h）无 Win32 依赖静态校验；
2. Win32 壳层结构校验（netease_window.cpp 零 .detach()、media.cpp 接入 MediaPollScheduler /
   ProbeBackoff / ExpiringPidMap 与 WinRT 事件唤醒）；
3. 编译并执行真实 C++23 测试程序（Linux 下启用 ASan+UBSan；存在 MinGW 时执行 Win32 交叉编译校验；
   Windows 下验证 C++23 源码与真实编译测试二进制，与 windows-latest CTest Release/ASan 保持一致）。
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
TESTS_DIR = REPO_ROOT / "Cpp" / "island-core" / "tests"
POLLING_HEADER = SRC_DIR / "media_polling.h"
MEDIA_H = SRC_DIR / "media.h"
MEDIA_CPP = SRC_DIR / "media.cpp"
NETEASE_WINDOW_H = SRC_DIR / "netease_window.h"
NETEASE_WINDOW_CPP = SRC_DIR / "netease_window.cpp"
MEDIA_FALLBACK_TEST = TESTS_DIR / "media_fallback_test.cpp"


class TestMediaPollingBackoffAndLeaksE2E(unittest.TestCase):
    def test_pure_cpp23_header_has_no_win32_dependency(self) -> None:
        self.assertTrue(POLLING_HEADER.is_file(), f"missing {POLLING_HEADER}")
        content = POLLING_HEADER.read_text(encoding="utf-8")
        forbidden_includes = (
            "<windows.h>",
            "<winrt/",
            "<uiautomation.h>",
            "<iphlpapi.h>",
            "<tlhelp32.h>",
        )
        for inc in forbidden_includes:
            self.assertNotIn(inc, content, f"media_polling.h must stay platform-neutral, found {inc}")
        self.assertIn("class MediaPollScheduler", content)
        self.assertIn("class ProbeBackoff", content)
        self.assertIn("class ExpiringPidMap", content)
        self.assertIn("class AttentionGuardController", content)

    def test_win32_shells_remove_detached_thread_and_unbounded_map(self) -> None:
        nw_cpp = NETEASE_WINDOW_CPP.read_text(encoding="utf-8")
        nw_h = NETEASE_WINDOW_H.read_text(encoding="utf-8")
        media_cpp = MEDIA_CPP.read_text(encoding="utf-8")
        media_h = MEDIA_H.read_text(encoding="utf-8")

        self.assertNotIn(".detach()", nw_cpp, "netease_window.cpp must not detach hook threads")
        self.assertIn("AttentionGuardController", nw_cpp)
        self.assertIn("shutdownAttentionGuard", nw_h)
        self.assertIn("shutdownAttentionGuard", nw_cpp)

        self.assertIn("media_polling::MediaPollScheduler", media_cpp)
        self.assertIn("media_polling::ProbeBackoff", media_cpp)
        self.assertIn("media_polling::ExpiringPidMap", media_cpp)
        self.assertNotIn("std::unordered_map<DWORD, ULONGLONG> lastAudioActiveMs", media_cpp)
        self.assertIn("SessionsChanged", media_cpp)
        self.assertIn("PlaybackInfoChanged", media_cpp)
        self.assertIn("TimelinePropertiesChanged", media_cpp)
        self.assertIn("wakeRequested", media_h)
        self.assertIn("notifyWake", media_h)
        self.assertIn("NeteaseWindow::shutdownAttentionGuard()", media_cpp)

    def test_compile_and_run_media_fallback_and_polling_suite(self) -> None:
        if sys.platform.startswith("linux"):
            gpp = shutil.which("g++")
            self.assertIsNotNone(gpp, "Linux 环境下必须具备 g++ 以编译运行 media_fallback_test")
            assert gpp is not None
            with tempfile.TemporaryDirectory(prefix="dotisle_media_poll_") as tmp:
                exe = Path(tmp) / "media_fallback_test"
                cmd = [
                    gpp,
                    "-std=c++23",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-Wshadow",
                    "-fsanitize=address,undefined",
                    "-pthread",
                    f"-I{REPO_ROOT / 'Cpp' / 'island-core' / 'include'}",
                    f"-I{SRC_DIR}",
                    str(MEDIA_FALLBACK_TEST),
                    str(SRC_DIR / "media_fallback.cpp"),
                    str(SRC_DIR / "sources.cpp"),
                    "-o",
                    str(exe),
                ]
                build = subprocess.run(cmd, capture_output=True, text=True, check=False)
                self.assertEqual(build.returncode, 0, f"g++ build failed:\n{build.stdout}\n{build.stderr}")

                run = subprocess.run([str(exe)], capture_output=True, text=True, check=False, timeout=60)
                self.assertEqual(run.returncode, 0, f"media_fallback_test failed:\n{run.stdout}\n{run.stderr}")
                match = re.search(r"media_fallback_test:\s*(\d+)\s*passed,\s*(\d+)\s*failed", run.stdout)
                self.assertIsNotNone(match, f"unexpected stdout: {run.stdout}")
                assert match is not None
                self.assertGreaterEqual(int(match.group(1)), 2000)
                self.assertEqual(int(match.group(2)), 0)

                mingw = shutil.which("x86_64-w64-mingw32-g++-posix") or shutil.which("x86_64-w64-mingw32-g++")
                if mingw:
                    win_exe = Path(tmp) / "media_fallback_test.exe"
                    cross_cmd = [
                        mingw,
                        "-std=c++23",
                        "-Wall",
                        "-Wextra",
                        "-Wno-unknown-pragmas",
                        "-pthread",
                        f"-I{REPO_ROOT / 'Cpp' / 'island-core' / 'include'}",
                        f"-I{SRC_DIR}",
                        str(MEDIA_FALLBACK_TEST),
                        str(SRC_DIR / "media_fallback.cpp"),
                        str(SRC_DIR / "sources.cpp"),
                        "-o",
                        str(win_exe),
                    ]
                    cross = subprocess.run(cross_cmd, capture_output=True, text=True, check=False)
                    self.assertEqual(cross.returncode, 0, f"MinGW cross-compile failed:\n{cross.stdout}\n{cross.stderr}")
                    self.assertTrue(win_exe.is_file() and win_exe.stat().st_size > 0)
        elif os.name == "nt":
            candidates: list[Path] = []
            explicit_exe = os.environ.get("DOTISLE_MEDIA_FALLBACK_TEST_EXE", "").strip()
            bin_dir = os.environ.get("DOTISLE_CPP_TEST_BIN_DIR", "").strip()
            if explicit_exe:
                exe_path = Path(explicit_exe)
                self.assertTrue(exe_path.is_file(), f"指定的 media_fallback_test.exe 不存在: {exe_path}")
                candidates.append(exe_path)
            elif bin_dir:
                exe_path = Path(bin_dir) / "media_fallback_test.exe"
                self.assertTrue(
                    exe_path.is_file(),
                    f"DOTISLE_CPP_TEST_BIN_DIR 中缺少 media_fallback_test.exe: {exe_path}",
                )
                candidates.append(exe_path)
            else:
                candidates = list(REPO_ROOT.glob("Cpp/island-core/**/media_fallback_test.exe"))

            self.assertTrue(
                candidates,
                "Windows 下必须提供已构建的 media_fallback_test.exe（通过 DOTISLE_MEDIA_FALLBACK_TEST_EXE 或 DOTISLE_CPP_TEST_BIN_DIR），严禁仅做静态回退",
            )
            run = subprocess.run([str(candidates[0])], capture_output=True, text=True, check=False, timeout=60)
            self.assertEqual(run.returncode, 0, f"media_fallback_test.exe failed:\n{run.stdout}\n{run.stderr}")
            match = re.search(r"media_fallback_test:\s*(\d+)\s*passed,\s*(\d+)\s*failed", run.stdout)
            self.assertIsNotNone(match, f"unexpected stdout: {run.stdout}")
            assert match is not None
            self.assertGreaterEqual(int(match.group(1)), 2000)
            self.assertEqual(int(match.group(2)), 0)


if __name__ == "__main__":
    unittest.main()
