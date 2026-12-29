"""DotIsle 原生 AI 会话审批与状态钩子 E2E 验证套件（兼容 Linux 与 Windows CI）。"""

from __future__ import annotations

import importlib.util
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
ISLAND_SRC = REPO_ROOT / "Cpp" / "island-core" / "src"
ISLAND_TESTS = REPO_ROOT / "Cpp" / "island-core" / "tests"
BRIDGE_SCRIPT = REPO_ROOT / "sdk" / "agent-hook" / "dotisle-agent-hook.py"
BRIDGE_README = REPO_ROOT / "sdk" / "agent-hook" / "README.md"


def _load_bridge_module():
    spec = importlib.util.spec_from_file_location("dotisle_agent_hook", BRIDGE_SCRIPT)
    assert spec and spec.loader
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


class AiSessionHooksE2ETest(unittest.TestCase):
    def test_agent_hook_bridge_and_readme_lifecycle_behavior(self) -> None:
        """在所有平台（含 Windows）真实执行桥接脚本分类逻辑与文档事件覆盖校验。"""
        mod = _load_bridge_module()

        # 阻塞事件：PermissionRequest / BeforeTool / PreToolUse AskUserQuestion -> waits=True
        for payload, ev in (
            ({"hook_event_name": "PermissionRequest", "tool_name": "Bash"}, ""),
            ({"hook_event_name": "BeforeTool", "tool_name": "Bash"}, ""),
            ({"hook_event_name": "PreToolUse", "tool_name": "AskUserQuestion"}, ""),
            ({"tool_name": "AskUserQuestion"}, "PreToolUse"),
        ):
            edge_payload, waits = mod.build_edge_payload(payload, source="claude", event=ev, cwd="/work/DotIsle")
            self.assertTrue(waits, f"阻塞事件应等待回复: {payload}")
            self.assertTrue(edge_payload["_edge"]["waits"])

        # 非阻塞异步生命周期事件 -> waits=False，避免阻塞终端
        for ev_name in (
            "PostToolUse",
            "PostToolUseFailure",
            "Stop",
            "SubagentStop",
            "UserPromptSubmit",
            "PreCompact",
            "PostCompact",
            "SessionEnd",
        ):
            edge_payload, waits = mod.build_edge_payload(
                {"hook_event_name": ev_name, "session_id": "s-1"},
                source="claude",
                event=ev_name,
                cwd="/work/DotIsle",
            )
            self.assertFalse(waits, f"异步生命周期事件不应阻塞: {ev_name}")
            self.assertFalse(edge_payload["_edge"]["waits"])

        # 普通 PreToolUse（非 AskUserQuestion）不阻塞
        _, normal_waits = mod.build_edge_payload(
            {"hook_event_name": "PreToolUse", "tool_name": "Read"},
            source="claude",
            cwd="/work/DotIsle",
        )
        self.assertFalse(normal_waits)

        # 文档必须覆盖全部生命周期钩子事件注册
        readme = BRIDGE_README.read_text(encoding="utf-8")
        for required_event in (
            "PermissionRequest",
            "PreToolUse",
            "PostToolUse",
            "PostToolUseFailure",
            "Stop",
            "SubagentStop",
            "UserPromptSubmit",
            "PreCompact",
            "PostCompact",
            "SessionEnd",
        ):
            self.assertIn(required_event, readme)

    def test_pure_cpp23_header_and_integration_contracts(self) -> None:
        hooks_h = (ISLAND_SRC / "ai_session_hooks.h").read_text(encoding="utf-8")
        ai_h = (ISLAND_SRC / "ai_session.h").read_text(encoding="utf-8")
        ai_cpp = (ISLAND_SRC / "ai_session.cpp").read_text(encoding="utf-8")
        model_cpp = (ISLAND_SRC / "model.cpp").read_text(encoding="utf-8")
        renderer_cpp = (ISLAND_SRC / "renderer.cpp").read_text(encoding="utf-8")

        for symbol in (
            "enum class HookEventKind",
            "enum class FreshnessState",
            "isValidUtf8",
            "truncateUtf8Safe",
            "buildCompleteAskUpdatedInput",
            "hookEventMatchesPending",
            "evaluateRunningFreshness",
            "buildNativeHookDecisionJson",
            "parseHookEventPayload",
            "class HookStateMachine",
            "kMaxJsonNodes",
            "kDefaultStaleThresholdSec = 600LL",
        ):
            self.assertIn(symbol, hooks_h)

        self.assertIn("struct AskQuestionItem", ai_h)
        self.assertIn("pendingToken", ai_h)
        self.assertIn("Compacting,", ai_h)
        self.assertIn("Stale,", ai_h)

        self.assertIn("FILE_FLAG_OVERLAPPED", ai_cpp)
        self.assertIn("CancelIoEx", ai_cpp)
        self.assertNotIn(".detach()", ai_cpp)
        self.assertIn("staleThresholdSec", model_cpp)
        self.assertIn("approvalTimeoutSec", model_cpp)
        self.assertIn("pendingToken", model_cpp)
        self.assertIn("TextKey::IslandAiTimeout", renderer_cpp)
        self.assertIn("TextKey::IslandAiCompacting", renderer_cpp)
        zh_catalog = json.loads((REPO_ROOT / "i18n" / "zh-CN.json").read_text(encoding="utf-8"))
        self.assertEqual(zh_catalog.get("island.ai.timeout"), "运行超时")
        self.assertEqual(zh_catalog.get("island.ai.compacting"), "上下文压缩中")

    def test_agent_hook_bridge_cli_handles_malformed_input_safely(self) -> None:
        """所有平台验证桥接脚本 CLI 畸形输入与未知参数均静默安全退出（绝不阻断上游 Agent）。"""
        py_exe = sys.executable or shutil.which("python") or "python"
        cli_res = subprocess.run(
            [py_exe, str(BRIDGE_SCRIPT), "--source", "claude"],
            input="{broken json",
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(cli_res.returncode, 0)
        self.assertEqual(cli_res.stdout, "")
        unknown_arg = subprocess.run(
            [py_exe, str(BRIDGE_SCRIPT), "--unknown-flag-safe-ignore"],
            input="{}",
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(unknown_arg.returncode, 0)
        self.assertEqual(unknown_arg.stdout, "")

    def test_cpp23_asan_ubsan_and_behavioral_protocol_e2e(self) -> None:
        """运行 C++23 真实行为测试（Linux 下以 ASan+UBSan 编译执行全部 19 组单测与独立探针；Windows 下强制执行已构建的 ai_session_test.exe）。"""
        if os.name != "posix":
            candidates: list[Path] = []
            explicit_exe = os.environ.get("DOTISLE_AI_SESSION_TEST_EXE", "").strip()
            bin_dir = os.environ.get("DOTISLE_CPP_TEST_BIN_DIR", "").strip()
            if explicit_exe:
                exe_path = Path(explicit_exe)
                self.assertTrue(exe_path.is_file(), f"指定的 ai_session_test.exe 不存在: {exe_path}")
                candidates.append(exe_path)
            elif bin_dir:
                exe_path = Path(bin_dir) / "ai_session_test.exe"
                self.assertTrue(exe_path.is_file(), f"DOTISLE_CPP_TEST_BIN_DIR 中缺少 ai_session_test.exe: {exe_path}")
                candidates.append(exe_path)
            else:
                candidates = list(REPO_ROOT.glob("Cpp/island-core/**/ai_session_test.exe"))

            self.assertTrue(
                candidates,
                "Windows 下必须提供已构建的 ai_session_test.exe（通过 DOTISLE_AI_SESSION_TEST_EXE 或 DOTISLE_CPP_TEST_BIN_DIR），严禁静默跳过",
            )
            res = subprocess.run([str(candidates[0])], capture_output=True, text=True, check=False)
            self.assertEqual(res.returncode, 0, f"ai_session_test.exe 失败:\n{res.stdout}\n{res.stderr}")
            self.assertIn("ALL 19 TEST GROUPS PASSED", res.stdout)
            return

        gxx = shutil.which("g++")
        self.assertIsNotNone(gxx, "POSIX 环境下必须具备 g++ 以运行 ai_session C++23 ASan/UBSan 测试")
        assert gxx is not None

        with tempfile.TemporaryDirectory(prefix="dotisle_ai_hooks_e2e_") as tmp_dir:
            tmp = Path(tmp_dir)

            # 1. 使用 ASan + UBSan 编译并运行完整 CTest 目标 ai_session_test.cpp（19 组）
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
            self.assertIn("ALL 19 TEST GROUPS PASSED", r_res.stdout)

            # 2. 编译独立 E2E 探针：验证完整 updatedInput、2021/2030 载荷时间戳不污染活跃时间、以及脏目录过滤
            probe_src = tmp / "e2e_probe.cpp"
            probe_src.write_text(
                r'''#include "ai_session.h"
#include "ai_session_hooks.h"
#include <cstdio>
#include <filesystem>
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

    // 场景 A：PreToolUse AskUserQuestion -> 点选回传标准 JSON（必须同时包含原始 questions 与 answers）
    auto tokQ = tracker.ingestHookPayload(
        R"({"hook_event_name":"PreToolUse","session_id":"e2e-1","tool_name":"AskUserQuestion","cwd":"C:/work/DotIsle",)"
        R"("tool_input":{"questions":[{"header":"部署","question":"选择发布环境？","multiSelect":false,"options":[{"label":"Staging"},{"label":"Prod"}]}]}})",
        kNow);
    if (!tokQ) return 10;
    auto qSess = tracker.findSession("claude-e2e-1");
    if (!qSess || qSess->promptKind != PromptKind::Question) return 11;
    std::string qDecision = buildHookDecisionJson(*qSess, "reply", "Staging");
    if (!tracker.respond("claude-e2e-1", "reply", "Staging", kNow + 1, *tokQ).ok) return 12;

    // 场景 B：载荷携带 2021 过去时间戳与 2030 未来时间戳 -> lastActivitySec 必须始终取真实到达时刻
    tracker.ingestHookPayload(
        R"({"hook_event_name":"PostToolUse","session_id":"e2e-ts-2021","tool_name":"Read","timestamp":"2021-01-01T00:00:00Z"})",
        kNow + 2);
    tracker.ingestHookPayload(
        R"({"hook_event_name":"PostToolUse","session_id":"e2e-ts-2030","tool_name":"Read","timestamp":"2030-01-01T00:00:00Z"})",
        kNow + 2);
    tracker.poll(kNow + 10);
    auto ts2021 = tracker.findSession("claude-e2e-ts-2021");
    auto ts2030 = tracker.findSession("claude-e2e-ts-2030");
    if (!ts2021 || ts2021->lastActivitySec != kNow + 2) return 20;
    if (!ts2030 || ts2030->lastActivitySec != kNow + 2) return 21;

    // 场景 C：超过 10 分钟无更新 -> 黄灯降级 Stale，且多年旧文件与无时间戳脏文件绝不出现
    tracker.poll(kNow + 650);
    auto staleHook = tracker.findSession("claude-e2e-ts-2021");
    if (!staleHook || staleHook->status != SessionStatus::Stale || !staleHook->stale) return 40;
    if (staleHook->lastActivitySec != kNow + 2) return 41;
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
            hso = data["decision"]["hookSpecificOutput"]
            self.assertEqual(hso["hookEventName"], "PreToolUse")
            self.assertEqual(hso["permissionDecision"], "allow")
            self.assertEqual(len(hso["updatedInput"]["questions"]), 1)
            self.assertEqual(hso["updatedInput"]["questions"][0]["question"], "选择发布环境？")
            self.assertEqual(hso["updatedInput"]["answers"]["选择发布环境？"], "Staging")
            self.assertEqual(data["staleStatus"], "stale")
            self.assertEqual(data["lastActivitySec"], 1797795002)


if __name__ == "__main__":
    unittest.main()
