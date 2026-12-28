# DotIsle 6.0 Agent 状态与岛上审批 Hook 接入指南

`dotisle-agent-hook.py` 通过 Windows 命名管道 `\\.\pipe\DotIsle.AgentHook` 与 DotIsle 6.0 灵动岛建立实时双向通道：
- **快捷一键配置**：推荐直接在点屿控制中心「AI 额度 → 配置来源 / 一键 Hook」自动写入 Claude Code / Cursor / Gemini CLI 配置，无需手改 JSON；
- **多 Agent 品牌胶囊与岛上审批**：收起态以品牌徽标 + 动作 + 目标单行展示，遇到阻塞审批事件（`PermissionRequest`、`PreToolUse` 的 `AskUserQuestion`、`BeforeTool`）时，可直接在灵动岛展开卡片点击「允许」或「拒绝」完成放行/驳回，或点击「跳回窗口」切回终端；
- **异步生命周期事件**：`PostToolUse`、`PostToolUseFailure`、`Stop`、`SubagentStop`、`UserPromptSubmit`、`PreCompact`、`PostCompact`、`SessionEnd` 用于实时同步工具状态、消解挂起审批以及任务完成后即时下岛。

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
