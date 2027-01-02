#!/usr/bin/env python3
"""DotIsle 本机 AI 额度桥接工具（零第三方依赖，作为 Hook 的补充通道）。

支持将任意本机开源聚合服务（默认 http://127.0.0.1:6736/v1/limits）或命令行工具
输出的标准 JSON（/v1/limits 对象、数组窗口格式或单条简写对象）通过带鉴权的
POST http://127.0.0.1:19876/quota 推送到点屿。

示例：
  1) 拉取本机聚合服务并推送到点屿：
     python dotisle-quota-bridge.py --from-url http://127.0.0.1:6736/v1/limits

  2) 从任意 CLI 工具的标准输出管道推送到点屿：
     your-cli usage --format json | python dotisle-quota-bridge.py --stdin
"""

from __future__ import annotations

import argparse
import json
import os
import pathlib
import sys
import urllib.error
import urllib.parse
import urllib.request


DEFAULT_SOURCE_URL = "http://127.0.0.1:6736/v1/limits"
DEFAULT_TARGET_URL = "http://127.0.0.1:19876/quota"


def validate_loopback_http(url: str) -> str:
    parsed = urllib.parse.urlparse(url.strip())
    if parsed.scheme != "http" or parsed.hostname not in ("127.0.0.1", "localhost"):
        raise ValueError(f"仅允许本机环回 HTTP 地址（127.0.0.1 / localhost），收到: {url!r}")
    if parsed.port is None or parsed.port < 1 or parsed.port > 65535:
        raise ValueError(f"缺少合法端口号: {url!r}")
    if parsed.username or parsed.password:
        raise ValueError("不允许在 URL 中携带用户信息")
    host = "127.0.0.1"
    path = parsed.path or "/"
    if parsed.query:
        path = f"{path}?{parsed.query}"
    return f"http://{host}:{parsed.port}{path}"


def locate_hook_token(explicit_token: str, data_dir: str) -> str:
    if explicit_token.strip():
        return explicit_token.strip()
    candidates: list[pathlib.Path] = []
    if data_dir.strip():
        candidates.append(pathlib.Path(data_dir.strip()) / "ai-sessions" / "hook.token")
    appdata = os.environ.get("APPDATA", "").strip()
    if appdata:
        candidates.append(pathlib.Path(appdata) / "LyricIsland" / "ai-sessions" / "hook.token")
    for path in candidates:
        if path.is_file():
            tok = path.read_text(encoding="utf-8").strip()
            if len(tok) >= 32:
                return tok
    raise RuntimeError(
        "未找到点屿本机 Hook 鉴权令牌（hook.token）。请先在点屿中启用 AI 会话监控，或通过 --token 指定。"
    )


def fetch_loopback_json(source_url: str, timeout: float) -> bytes:
    safe_url = validate_loopback_http(source_url)
    req = urllib.request.Request(safe_url, headers={"Accept": "application/json"}, method="GET")
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    with opener.open(req, timeout=timeout) as resp:
        return resp.read(512 * 1024)


def push_to_dotisle(payload: bytes, target_url: str, token: str, timeout: float) -> dict:
    safe_target = validate_loopback_http(target_url)
    # 先校验为合法 JSON，避免把非 JSON 噪音发往本机 Hook 端口
    json.loads(payload.decode("utf-8"))
    req = urllib.request.Request(
        safe_target,
        data=payload,
        headers={
            "Authorization": f"Bearer {token}",
            "Content-Type": "application/json",
            "Accept": "application/json",
        },
        method="POST",
    )
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    with opener.open(req, timeout=timeout) as resp:
        body = resp.read(64 * 1024).decode("utf-8", errors="replace")
        return json.loads(body) if body else {"ok": True}


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="DotIsle AI 额度本机桥接推送工具")
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--from-url", default=DEFAULT_SOURCE_URL, help=f"本机环回 JSON 来源地址（默认 {DEFAULT_SOURCE_URL}）")
    group.add_argument("--stdin", action="store_true", help="从标准输入读取 JSON 载荷并推送到点屿")
    parser.add_argument("--target", default=DEFAULT_TARGET_URL, help=f"点屿 Hook 额度端点（默认 {DEFAULT_TARGET_URL}）")
    parser.add_argument("--data-dir", default="", help="可选：点屿数据目录（包含 ai-sessions/hook.token）")
    parser.add_argument("--token", default="", help="可选：直接指定 Hook Bearer Token")
    parser.add_argument("--timeout", type=float, default=5.0, help="HTTP 超时秒数（默认 5.0）")
    args = parser.parse_args(argv)

    try:
        token = locate_hook_token(args.token, args.data_dir)
        payload = sys.stdin.buffer.read(512 * 1024) if args.stdin else fetch_loopback_json(args.from_url, args.timeout)
        result = push_to_dotisle(payload, args.target, token, args.timeout)
        print(json.dumps(result, ensure_ascii=False))
        return 0 if result.get("ok") else 1
    except (ValueError, RuntimeError, UnicodeDecodeError, json.JSONDecodeError, urllib.error.URLError) as exc:
        print(json.dumps({"ok": False, "error": str(exc)}, ensure_ascii=False), file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
