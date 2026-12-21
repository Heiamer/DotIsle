# DotIsle Agent 问答与审批 Hook 接入指南

`dotisle-agent-hook.py` 通过 Windows 命名管道 `\\.\pipe\DotIsle.AgentHook` 与 DotIsle 灵动岛建立实时双向阻塞通道。

## Claude Code (`~/.claude/settings.json`)

```json
{
  "hooks": {
    "PermissionRequest": [
      {
        "matcher": "*",
        "hooks": [
          { "type": "command", "command": "python \"<DotIsle路径>/sdk/agent-hook/dotisle-agent-hook.py\" --source claude", "timeout": 86400 }
        ]
      }
    ],
    "PreToolUse": [
      {
        "matcher": "AskUserQuestion",
        "hooks": [
          { "type": "command", "command": "python \"<DotIsle路径>/sdk/agent-hook/dotisle-agent-hook.py\" --source claude", "timeout": 86400 }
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
          { "type": "command", "command": "python \"<DotIsle路径>/sdk/agent-hook/dotisle-agent-hook.py\" --source antigravity", "timeout": 86400 }
        ]
      }
    ]
  }
}
```
