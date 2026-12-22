# DotIsle Agent 问答与审批 Hook 接入指南

`dotisle-agent-hook.py` 通过 Windows 命名管道 `\\.\pipe\DotIsle.AgentHook` 与 DotIsle 灵动岛建立实时双向通道：
- 阻塞事件（`PermissionRequest`、`PreToolUse` 的 `AskUserQuestion`、`BeforeTool`）支持上岛审批/直答或交还终端；
- 异步生命周期事件（`PostToolUse`、`PostToolUseFailure`、`Stop`、`SubagentStop`、`UserPromptSubmit`、`PreCompact`、`PostCompact`、`SessionEnd`）用于终端确认后即时消解挂起卡片、展示上下文压缩态以及会话结束清理。

## Claude Code (`~/.claude/settings.json`)

```json
{
  "hooks": {
    "PermissionRequest": [
      {
        "matcher": "*",
        "hooks": [
          { "type": "command", "command": "python \"<DotIsle路径>/sdk/agent-hook/dotisle-agent-hook.py\" --source claude --event PermissionRequest", "timeout": 86400 }
        ]
      }
    ],
    "PreToolUse": [
      {
        "matcher": "AskUserQuestion",
        "hooks": [
          { "type": "command", "command": "python \"<DotIsle路径>/sdk/agent-hook/dotisle-agent-hook.py\" --source claude --event PreToolUse", "timeout": 86400 }
        ]
      }
    ],
    "PostToolUse": [
      {
        "matcher": "*",
        "hooks": [
          { "type": "command", "command": "python \"<DotIsle路径>/sdk/agent-hook/dotisle-agent-hook.py\" --source claude --event PostToolUse", "timeout": 10 }
        ]
      }
    ],
    "PostToolUseFailure": [
      {
        "matcher": "*",
        "hooks": [
          { "type": "command", "command": "python \"<DotIsle路径>/sdk/agent-hook/dotisle-agent-hook.py\" --source claude --event PostToolUseFailure", "timeout": 10 }
        ]
      }
    ],
    "UserPromptSubmit": [
      {
        "hooks": [
          { "type": "command", "command": "python \"<DotIsle路径>/sdk/agent-hook/dotisle-agent-hook.py\" --source claude --event UserPromptSubmit", "timeout": 10 }
        ]
      }
    ],
    "PreCompact": [
      {
        "hooks": [
          { "type": "command", "command": "python \"<DotIsle路径>/sdk/agent-hook/dotisle-agent-hook.py\" --source claude --event PreCompact", "timeout": 10 }
        ]
      }
    ],
    "PostCompact": [
      {
        "hooks": [
          { "type": "command", "command": "python \"<DotIsle路径>/sdk/agent-hook/dotisle-agent-hook.py\" --source claude --event PostCompact", "timeout": 10 }
        ]
      }
    ],
    "Stop": [
      {
        "hooks": [
          { "type": "command", "command": "python \"<DotIsle路径>/sdk/agent-hook/dotisle-agent-hook.py\" --source claude --event Stop", "timeout": 10 }
        ]
      }
    ],
    "SubagentStop": [
      {
        "hooks": [
          { "type": "command", "command": "python \"<DotIsle路径>/sdk/agent-hook/dotisle-agent-hook.py\" --source claude --event SubagentStop", "timeout": 10 }
        ]
      }
    ],
    "SessionEnd": [
      {
        "hooks": [
          { "type": "command", "command": "python \"<DotIsle路径>/sdk/agent-hook/dotisle-agent-hook.py\" --source claude --event SessionEnd", "timeout": 10 }
        ]
      }
    ]
  }
}
```

## Gemini CLI / Google Antigravity (`~/.gemini/settings.json`)

```json
{
  "hooks": {
    "BeforeTool": [
      {
        "matcher": "*",
        "hooks": [
          { "type": "command", "command": "python \"<DotIsle路径>/sdk/agent-hook/dotisle-agent-hook.py\" --source antigravity --event BeforeTool", "timeout": 86400 }
        ]
      }
    ],
    "AfterTool": [
      {
        "matcher": "*",
        "hooks": [
          { "type": "command", "command": "python \"<DotIsle路径>/sdk/agent-hook/dotisle-agent-hook.py\" --source antigravity --event PostToolUse", "timeout": 10 }
        ]
      }
    ]
  }
}
```
