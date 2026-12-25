"""Polling, hashing, strict directory cleanup, and UTF-8 I/O helpers for DotIsle E2E tests."""

from __future__ import annotations

import hashlib
import shutil
import sys
import time
from collections.abc import Callable
from pathlib import Path
from typing import TypeVar

T = TypeVar("T")


def configure_utf8_io() -> None:
    """Ensure Windows non-UTF-8 consoles do not fail on UTF-8 output."""
    for stream_name in ("stdout", "stderr"):
        stream = getattr(sys, stream_name, None)
        if stream is not None and hasattr(stream, "reconfigure"):
            try:
                stream.reconfigure(encoding="utf-8", errors="replace")
            except (OSError, ValueError):
                pass


def sha256_bytes(data: bytes, *, uppercase: bool = True) -> str:
    digest = hashlib.sha256(data).hexdigest()
    return digest.upper() if uppercase else digest


def sha256_file(path: Path, *, uppercase: bool = False) -> str:
    with Path(path).open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    return digest.upper() if uppercase else digest


def strict_rmtree(
    path: Path,
    *,
    timeout_s: float = 4.0,
    retries: int | None = None,
    delay: float = 0.15,
    preserve_primary_exception: bool = False,
) -> None:
    """Strictly remove a directory tree without ignore_errors so leaked handles fail loudly."""
    target = Path(path)
    if not target.exists():
        return

    last_error: OSError | None = None
    if retries is not None:
        attempts = max(1, retries)
        for attempt in range(attempts):
            try:
                shutil.rmtree(target)
                return
            except OSError as exc:
                last_error = exc
                if attempt + 1 < attempts:
                    time.sleep(delay)
    else:
        deadline = time.monotonic() + max(0.0, timeout_s)
        while True:
            try:
                shutil.rmtree(target)
                return
            except OSError as exc:
                last_error = exc
                if time.monotonic() >= deadline:
                    break
                time.sleep(delay)

    msg = f"清理测试目录失败（疑似句柄泄漏或进程未释放文件）: {target} -> {last_error}"
    if preserve_primary_exception and sys.exc_info()[0] is not None:
        print(f"[e2e_harness] cleanup warning (preserving primary failure): {msg}", flush=True)
        return
    raise RuntimeError(msg) from last_error


def wait_until(
    predicate: Callable[[], T],
    *,
    timeout: float = 20.0,
    interval: float = 0.1,
    label: str = "condition",
    error_cls: type[Exception] = TimeoutError,
) -> T:
    """Poll predicate until it returns a truthy value or timeout expires."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        result = predicate()
        if result:
            return result
        time.sleep(interval)
    raise error_cls(f"Timed out waiting for {label} (>{timeout:.1f}s)")
