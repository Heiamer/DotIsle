#!/usr/bin/env python3
r"""
DotIsle Windows Agent Hook 桥接脚本
零第三方依赖，支持 Claude Code / Codex CLI / Gemini CLI / Google Antigravity。

工作原理：
1. 从 stdin 读取 Agent 传入的 Hook JSON；
2. 自动判定是否为需要人工回复/审批的阻塞事件（PermissionRequest / BeforeTool / PreToolUse AskUserQuestion），
   以及异步生命周期事件（PostToolUse / PostToolUseFailure / Stop / SubagentStop / UserPromptSubmit / PreCompact / PostCompact / SessionEnd）；
3. 连接本机 Windows 命名管道 \\.\pipe\DotIsle.AgentHook 发送载荷；
   - 若 DotIsle 未运行，静默以 exit 0 退出，绝不阻塞终端；
   - 若为阻塞事件，等待用户在 DotIsle 灵动岛点击选项/批准/拒绝/交还终端后，将标准决策 JSON 原样写到 stdout；
   - 若为异步生命周期事件，发送后立即退出，用于同步消解挂起审批卡片、切换压缩态或清理结束会话。
"""
import argparse
import json
import os
import sys

PIPE_PATH = os.environ.get("DOTISLE_AGENT_HOOK_PIPE") or r"\\.\pipe\DotIsle.AgentHook"
PERMISSION_EVENTS = {"PermissionRequest", "permission_request", "BeforeTool", "before_tool"}
ASK_USER_TOOLS = {"AskUserQuestion", "ask_user_question", "ask_question"}
ASYNC_LIFECYCLE_EVENTS = {
    "PostToolUse",
    "post_tool_use",
    "PostToolUseFailure",
    "post_tool_use_failure",
    "Stop",
    "SubagentStop",
    "subagent_stop",
    "UserPromptSubmit",
    "user_prompt_submit",
    "PreCompact",
    "pre_compact",
    "PostCompact",
    "post_compact",
    "SessionEnd",
    "session_end",
}
NOTIFICATION_EVENTS = {"Notification", "notification", "afterAgentThought", "errorOccurred"}


def _event_name(data: dict, fallback: str = "") -> str:
    for key in ("hook_event_name", "hookEventName", "eventName", "event"):
        v = data.get(key)
        if isinstance(v, str) and v.strip():
            return v.strip()
    return fallback.strip()


def _waits_for_answer(data: dict, fallback_event: str = "") -> bool:
    ev = _event_name(data, fallback_event)
    if ev in ASYNC_LIFECYCLE_EVENTS:
        return False
    if ev in PERMISSION_EVENTS:
        return True
    if ev in ("PreToolUse", "pre_tool_use", "") and data.get("tool_name") in ASK_USER_TOOLS:
        return True
    return ev in NOTIFICATION_EVENTS and isinstance(data.get("question"), str) and bool(data["question"].strip())


def build_edge_payload(data: dict, source: str = "", event: str = "", cwd: str = "") -> tuple[dict, bool]:
    payload = dict(data)
    waits = _waits_for_answer(payload, event)
    payload["_edge"] = {
        "v": 1,
        "source": source,
        "event": event or _event_name(payload, event),
        "cwd": cwd,
        "waits": waits,
    }
    return payload, waits


def main() -> int:
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--source", default="")
    parser.add_argument("--event", default="")
    args, _ = parser.parse_known_args()

    raw = sys.stdin.read()
    if not raw.strip():
        return 0
    try:
        data = json.loads(raw)
        if not isinstance(data, dict):
            return 0
    except (ValueError, RecursionError):
        return 0

    payload, waits = build_edge_payload(
        data,
        source=args.source or os.environ.get("DOTISLE_AGENT_SOURCE", ""),
        event=args.event,
        cwd=os.getcwd(),
    )
    encoded = (json.dumps(payload, ensure_ascii=False) + "\n").encode("utf-8")

    try:
        with open(PIPE_PATH, "r+b", buffering=0) as pipe:
            pipe.write(encoded)
            if waits:
                reply = pipe.read().decode("utf-8", "replace").strip()
                if reply and reply != "{}":
                    sys.stdout.write(reply)
                    sys.stdout.flush()
    except OSError:
        # DotIsle 未运行或管道未就绪时静默放行，交回终端原生交互
        return 0
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
