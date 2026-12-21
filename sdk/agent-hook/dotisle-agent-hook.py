#!/usr/bin/env python3
"""
DotIsle Windows Agent Hook 桥接脚本（借鉴 CodeIsland hook-edge-protocol）
零第三方依赖，支持 Claude Code / Codex CLI / Gemini CLI / Google Antigravity。

工作原理：
1. 从 stdin 读取 Agent 传入的 Hook JSON；
2. 自动判定是否为需要人工回复/审批的阻塞事件（PermissionRequest / BeforeTool / AskUserQuestion）；
3. 连接本机 Windows 命名管道 \\.\pipe\DotIsle.AgentHook 发送载荷；
   - 若 DotIsle 未运行，静默以 exit 0 退出，绝不阻塞终端；
   - 若为阻塞事件，等待用户在 DotIsle 灵动岛点击选项/批准/拒绝后，将标准决策 JSON 原样写到 stdout。
"""
import argparse
import json
import os
import sys

PIPE_PATH = os.environ.get("DOTISLE_AGENT_HOOK_PIPE") or r"\\.\pipe\DotIsle.AgentHook"
PERMISSION_EVENTS = {"PermissionRequest", "permission_request", "BeforeTool"}
NOTIFICATION_EVENTS = {"Notification", "notification", "afterAgentThought", "errorOccurred"}


def _event_name(data: dict) -> str:
    for key in ("hook_event_name", "hookEventName", "eventName", "event"):
        v = data.get(key)
        if isinstance(v, str) and v:
            return v
    return ""


def _waits_for_answer(data: dict) -> bool:
    ev = _event_name(data)
    if ev in PERMISSION_EVENTS:
        return True
    if data.get("tool_name") in ("AskUserQuestion", "ask_question"):
        return True
    return ev in NOTIFICATION_EVENTS and isinstance(data.get("question"), str) and bool(data["question"].strip())


def main() -> int:
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--source", default="")
    parser.add_argument("--event", default="")
    args, _ = parser.parse_known_args()

    raw = sys.stdin.read()
    if not raw.strip():
        return 0
    try:
        payload = json.loads(raw)
        if not isinstance(payload, dict):
            return 0
    except Exception:
        return 0

    waits = _waits_for_answer(payload)
    payload["_edge"] = {
        "v": 1,
        "source": args.source or os.environ.get("DOTISLE_AGENT_SOURCE", ""),
        "event": args.event,
        "cwd": os.getcwd(),
        "waits": waits,
    }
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
