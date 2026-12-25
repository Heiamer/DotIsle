"""Unified consent.json and isolated settings.json fixture builders for DotIsle E2E tests."""

from __future__ import annotations

import hashlib
import json
import time
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parents[2]
CONSENT_REVISION = "2026-11-17.1"
DEFAULT_DISCLAIMER_PATH = REPO_ROOT / "Go" / "settings-center" / "consent" / "disclaimer.zh-CN.txt"

DEFAULT_ISOLATED_SETTINGS: dict[str, Any] = {
    "AutoStart": False,
    "AutoCheckUpdatesEnabled": False,
    "DeviceRemindersEnabled": False,
    "SystemStateHintsEnabled": False,
    "NotificationsEnabled": False,
    "TodoSoundEnabled": False,
    "NotificationSoundEnabled": False,
    "DeviceSoundEnabled": False,
    "GestureTutorialSeen": True,
    "OnlineSongInfo": False,
}


def detect_runtime_version(runtime: Path, *, fallback: str | None = None) -> str:
    """Read application version from Assets/RuntimeFiles.json or Portable.json."""
    runtime_path = Path(runtime)
    inv_path = runtime_path / "Assets" / "RuntimeFiles.json"
    if inv_path.is_file():
        inv = json.loads(inv_path.read_text(encoding="utf-8"))
        ver = str(inv.get("version") or "").strip()
        if ver:
            return ver
    portable_path = runtime_path / "Portable.json"
    if portable_path.is_file():
        portable = json.loads(portable_path.read_text(encoding="utf-8"))
        ver = str(portable.get("version") or "").strip()
        if ver:
            return ver
    if fallback is not None:
        return fallback
    raise RuntimeError(
        f"Cannot detect runtime version from {runtime_path} (missing RuntimeFiles.json / Portable.json)"
    )


def load_disclaimer_text(disclaimer_path: Path | None = None) -> str:
    path = DEFAULT_DISCLAIMER_PATH if disclaimer_path is None else Path(disclaimer_path)
    return path.read_text(encoding="utf-8")


def build_consent_payload(
    app_version: str,
    *,
    disclaimer_text: str | None = None,
    revision: str = CONSENT_REVISION,
    accepted_at_unix: int | None = None,
) -> dict[str, Any]:
    """Build a canonical consent.json payload matching Go/settings-center/consent schema."""
    text = load_disclaimer_text() if disclaimer_text is None else disclaimer_text
    return {
        "appVersion": str(app_version),
        "revision": revision,
        "sha256": hashlib.sha256(text.encode("utf-8")).hexdigest(),
        "accepted": True,
        "acceptedAtUnix": int(time.time()) if accepted_at_unix is None else int(accepted_at_unix),
    }


def write_consent_json(
    data_dir: Path,
    *,
    runtime: Path | None = None,
    app_version: str | None = None,
    fallback_version: str | None = None,
    disclaimer_path: Path | None = None,
    accepted_at_unix: int | None = None,
) -> Path:
    """Write a schema-compliant consent.json into an isolated test data directory."""
    if app_version is None:
        if runtime is None:
            raise ValueError("Either runtime or app_version must be provided to write_consent_json")
        app_version = detect_runtime_version(runtime, fallback=fallback_version)
    target_dir = Path(data_dir)
    target_dir.mkdir(parents=True, exist_ok=True)
    text = load_disclaimer_text(disclaimer_path)
    payload = build_consent_payload(
        app_version,
        disclaimer_text=text,
        accepted_at_unix=accepted_at_unix,
    )
    out = target_dir / "consent.json"
    out.write_text(json.dumps(payload, ensure_ascii=False), encoding="utf-8")
    return out


def default_isolated_settings(**overrides: Any) -> dict[str, Any]:
    settings = dict(DEFAULT_ISOLATED_SETTINGS)
    settings.update(overrides)
    return settings


def write_isolated_settings(data_dir: Path, **overrides: Any) -> Path:
    target_dir = Path(data_dir)
    target_dir.mkdir(parents=True, exist_ok=True)
    out = target_dir / "settings.json"
    out.write_text(
        json.dumps(default_isolated_settings(**overrides), ensure_ascii=False),
        encoding="utf-8",
    )
    return out
