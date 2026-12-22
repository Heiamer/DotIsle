#!/usr/bin/env python3
"""DotIsle 原生 AI 会话审批与状态钩子 E2E 验证套件（兼容 Linux 与 Windows CI）。"""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
ISLAND_SRC = REPO_ROOT / "Cpp" / "island-core" / "src"
ISLAND_TESTS = REPO_ROOT / "Cpp" / "island-core" / "tests"


class AiSessionHooksE2ETest(unittest.TestCase):
    def test_pure_cpp23_header_and_integration_contracts(self) -> None:
        hooks_h = (ISLAND_SRC / "ai_session_hooks.h").read_text(encoding="utf-8")
        ai_h = (ISLAND_SRC / "ai_session.h").read_text(encoding="utf-8")
        ai_cpp = (ISLAND_SRC / "ai_session.cpp").read_text(encoding="utf-8")
        model_cpp = (ISLAND_SRC / "model.cpp").read_text(encoding="utf-8")
        renderer_cpp = (ISLAND_SRC / "renderer.cpp").read_text(encoding="utf-8")

        for symbol in (
            "enum class HookEventKind",
            "enum class FreshnessState",
            "truncateUtf8Safe",
            "evaluateRunningFreshness",
            "buildNativeHookDecisionJson",
            "parseHookEventPayload",
            "class HookStateMachine",
            "kDefaultStaleThresholdSec = 600LL",
        ):
            self.assertIn(symbol, hooks_h)

        self.assertIn("Compacting,", ai_h)
        self.assertIn("Stale,", ai_h)
        self.assertIn("ingestHookPayload(", ai_h)
        self.assertIn("disconnectPendingHook(", ai_h)

        self.assertIn('#include "ai_session_hooks.h"', ai_cpp)
        self.assertIn("PeekNamedPipe(", ai_cpp)
        self.assertIn("ERROR_BROKEN_PIPE", ai_cpp)
        self.assertIn("SessionStatus::Compacting", model_cpp)
        self.assertIn("SessionStatus::Stale", model_cpp)
        self.assertIn('L"运行超时"', renderer_cpp)
        self.assertIn('L"上下文压缩中"', renderer_cpp)

    def test_no_fake_timestamp_fallback_in_ai_session_sources(self) -> None:
        forbidden_tokens = (
            "fallback" + "NowSec",
            "fake" + "Active",
            "dummy" + "Active",
            "mock" + "Active",
        )
        for path in (
            ISLAND_SRC / "ai_session_hooks.h",
            ISLAND_SRC / "ai_session.h",
            ISLAND_SRC / "ai_session.cpp",
            ISLAND_TESTS / "ai_session_test.cpp",
        ):
            text = path.read_text(encoding="utf-8")
            for token in forbidden_tokens:
                self.assertNotIn(token, text, f"{path.name} 不得包含伪降级标识符 {token}")

    def test_cpp23_asan_ubsan_and_dirty_environment_e2e(self) -> None:
        gxx = shutil.which("g++")
        if os.name != "posix" or not gxx:
            # Windows CI 的 C++23 Release + MSVC ASan 独立 job 会编译并执行完整 ai_session_test（含真实 Named Pipe）
            self.assertTrue((ISLAND_TESTS / "ai_session_test.cpp").is_file())
            return

        with tempfile.TemporaryDirectory(prefix="dotisle_ai_hooks_e2e_") as tmp_dir:
            tmp = Path(tmp_dir)

            # 1. 使用 ASan + UBSan 编译并运行完整 CTest 目标 ai_session_test.cpp
            unit_bin = tmp / "ai_session_test_asan"
            compile_cmd = [
                gxx,
                "-std=c++23",
                "-g",
                "-O1",
                "-fsanitize=address,undefined",
                "-fno-omit-frame-pointer",
                "-Wall",
                "-Wextra",
                "-Werror",
                f"-I{ISLAND_SRC}",
                str(ISLAND_TESTS / "ai_session_test.cpp"),
                str(ISLAND_SRC / "ai_session.cpp"),
                "-o",
                str(unit_bin),
            ]
            c_res = subprocess.run(compile_cmd, capture_output=True, text=True, check=False)
            self.assertEqual(c_res.returncode, 0, f"编译失败:\n{c_res.stderr}")

            r_res = subprocess.run([str(unit_bin)], capture_output=True, text=True, check=False)
            self.assertEqual(r_res.returncode, 0, f"运行失败:\n{r_res.stdout}\n{r_res.stderr}")
            self.assertIn("ALL 13 TEST GROUPS PASSED", r_res.stdout)

            # 2. 编译独立 E2E 探针：验证真实脏目录与全生命周期钩子流转输出 JSON
            probe_src = tmp / "e2e_probe.cpp"
            probe_src.write_text(
                r'''#include "ai_session.h"
#include "ai_session_hooks.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace island::ai_session;

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    std::filesystem::path root(argv[1]);
    constexpr int64_t kNow = 1797795000LL;

    AiSessionTracker tracker;
    Config cfg;
    cfg.enabled = true;
    cfg.allowApproval = true;
    cfg.approvalTimeoutSec = 15;
    tracker.setConfig(cfg);
    SearchPaths sp;
    sp.claudeRoot = root / ".claude";
    sp.codexRoot = root / ".codex";
    sp.geminiRoot = root / ".gemini";
    sp.dataDir = root / "Data";
    tracker.setSearchPaths(sp);
    tracker.setProcessProbe([] {
        return std::vector<RunningProcess>{{9101, 1, "claude.exe", "claude", "DotIsle"}};
    });

    // 场景 A：PreToolUse AskUserQuestion -> 点选回传标准 JSON
    auto tokQ = tracker.ingestHookPayload(
        R"({"hook_event_name":"PreToolUse","session_id":"e2e-1","tool_name":"AskUserQuestion","cwd":"C:/work/DotIsle",)"
        R"("tool_input":{"questions":[{"header":"部署","question":"选择发布环境？","options":[{"label":"Staging"},{"label":"Prod"}]}]}})",
        kNow);
    if (!tokQ) return 10;
    auto qSess = tracker.findSession("claude-e2e-1");
    if (!qSess || qSess->promptKind != PromptKind::Question) return 11;
    std::string qDecision = buildHookDecisionJson(*qSess, "reply", "Staging");
    if (!tracker.respond("claude-e2e-1", "reply", "Staging", kNow + 1).ok) return 12;

    // 场景 B：终端直接处理后收到 PostToolUse -> 审批立即关闭
    auto tokP = tracker.ingestHookPayload(
        R"({"hook_event_name":"PermissionRequest","session_id":"e2e-2","tool_name":"Bash","tool_input":{"command":"ctest"}})",
        kNow + 2);
    if (!tokP) return 20;
    tracker.ingestHookPayload(
        R"({"hook_event_name":"PostToolUse","session_id":"e2e-2","tool_name":"Bash"})",
        kNow + 3);
    auto pAfter = tracker.findSession("claude-e2e-2");
    if (!pAfter || pAfter->hookWaiting || pAfter->status != SessionStatus::Running) return 21;

    // 场景 C：PreCompact -> Compacting -> PostCompact -> Running
    tracker.ingestHookPayload(R"({"hook_event_name":"PreCompact","session_id":"e2e-2"})", kNow + 4);
    auto cPre = tracker.findSession("claude-e2e-2");
    if (!cPre || cPre->status != SessionStatus::Compacting) return 30;
    tracker.ingestHookPayload(R"({"hook_event_name":"PostCompact","session_id":"e2e-2"})", kNow + 5);
    auto cPost = tracker.findSession("claude-e2e-2");
    if (!cPost || cPost->status != SessionStatus::Running) return 31;

    // 场景 D：超过 10 分钟无更新 -> 黄灯降级 Stale，且多年旧文件与无时间戳脏文件不出现
    tracker.poll(kNow + 650);
    auto staleHook = tracker.findSession("claude-e2e-2");
    if (!staleHook || staleHook->status != SessionStatus::Stale || !staleHook->stale) return 40;
    if (staleHook->lastActivitySec != kNow + 5) return 41;
    if (tracker.findSession("claude-ancient-2021").has_value()) return 42;
    if (tracker.findSession("claude-no-ts").has_value()) return 43;

    std::cout << "{\"decision\":" << qDecision << ",\"staleStatus\":\"" << staleHook->statusText
              << "\",\"lastActivitySec\":" << staleHook->lastActivitySec << "}\n";
    return 0;
}
''',
                encoding="utf-8",
            )

            # 构造真实脏环境文件（多年陈旧 + 无时间戳 + 畸形 JSON）
            claude_proj = tmp / ".claude" / "projects" / "dirty"
            claude_proj.mkdir(parents=True)
            (claude_proj / "ancient.jsonl").write_text(
                '{"sessionId":"ancient-2021","timestamp":"2021-01-01T00:00:00Z","status":"running"}\n',
                encoding="utf-8",
            )
            (claude_proj / "no_ts.jsonl").write_text(
                '{"sessionId":"no-ts","status":"running"}\n',
                encoding="utf-8",
            )
            (claude_proj / "corrupt.jsonl").write_text("{bad json\n", encoding="utf-8")

            probe_bin = tmp / "e2e_probe"
            p_compile = subprocess.run(
                [
                    gxx,
                    "-std=c++23",
                    "-g",
                    "-O1",
                    "-fsanitize=address,undefined",
                    "-fno-omit-frame-pointer",
                    "-Wall",
                    "-Wextra",
                    f"-I{ISLAND_SRC}",
                    str(probe_src),
                    str(ISLAND_SRC / "ai_session.cpp"),
                    "-o",
                    str(probe_bin),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(p_compile.returncode, 0, f"E2E 探针编译失败:\n{p_compile.stderr}")

            p_run = subprocess.run([str(probe_bin), str(tmp)], capture_output=True, text=True, check=False)
            self.assertEqual(p_run.returncode, 0, f"E2E 探针运行失败:\n{p_run.stdout}\n{p_run.stderr}")
            data = json.loads(p_run.stdout.strip())
            self.assertEqual(data["decision"]["hookSpecificOutput"]["hookEventName"], "PreToolUse")
            self.assertEqual(data["decision"]["hookSpecificOutput"]["permissionDecision"], "allow")
            self.assertEqual(
                data["decision"]["hookSpecificOutput"]["updatedInput"]["answers"]["选择发布环境？"],
                "Staging",
            )
            self.assertEqual(data["staleStatus"], "stale")
            self.assertEqual(data["lastActivitySec"], 1797795005)


if __name__ == "__main__":
    unittest.main()
