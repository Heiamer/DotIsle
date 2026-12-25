"""DotIsle 单一权威验证契约模块（供 PR 门禁、发布 E2E、全链路门禁与 CI 工作流共同消费）。"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Any

DEFAULT_CONTRACT_PATH = Path(__file__).resolve().with_name("verification_contract.json")


def configure_utf8_io() -> None:
    """确保 Windows 默认非 UTF-8 控制台下输出中文不触发 UnicodeEncodeError。"""
    for stream_name in ("stdout", "stderr"):
        stream = getattr(sys, stream_name, None)
        if stream is not None and hasattr(stream, "reconfigure"):
            try:
                stream.reconfigure(encoding="utf-8", errors="replace")
            except (OSError, ValueError):
                pass


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest().upper()


@dataclass(frozen=True)
class VerificationContract:
    schema_version: int
    crystal_shader_path: str
    crystal_shader_sha256: str
    required_binaries: frozenset[str]
    forbidden_binaries: frozenset[str]
    required_desktop_exports: tuple[str, ...]
    required_runtime_paths: tuple[str, ...]
    leaked_data_extensions: frozenset[str]
    require_wav_in_sounds: bool


def load_verification_contract(contract_path: Path | None = None) -> VerificationContract:
    path = contract_path or DEFAULT_CONTRACT_PATH
    raw = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(raw, dict):
        raise TypeError(f"验证契约必须是 JSON 对象: {path}")

    shader = raw.get("crystal_shader")
    if not isinstance(shader, dict):
        raise TypeError(f"验证契约缺少 crystal_shader 配置: {path}")

    shader_path = str(shader.get("path") or "").strip()
    shader_sha256 = str(shader.get("sha256") or "").strip().upper()
    if not shader_path or not re.fullmatch(r"[0-9A-F]{64}", shader_sha256):
        raise ValueError(f"验证契约 crystal_shader 配置无效: {shader!r}")

    return VerificationContract(
        schema_version=int(raw.get("schema_version") or 1),
        crystal_shader_path=shader_path,
        crystal_shader_sha256=shader_sha256,
        required_binaries=frozenset(str(x) for x in raw.get("required_binaries", [])),
        forbidden_binaries=frozenset(str(x).lower() for x in raw.get("forbidden_binaries", [])),
        required_desktop_exports=tuple(str(x) for x in raw.get("required_desktop_exports", [])),
        required_runtime_paths=tuple(str(x) for x in raw.get("required_runtime_paths", [])),
        leaked_data_extensions=frozenset(str(x).lower() for x in raw.get("leaked_data_extensions", [])),
        require_wav_in_sounds=bool(raw.get("require_wav_in_sounds", True)),
    )


def verify_crystal_shader(
    repo_root: Path,
    contract: VerificationContract | None = None,
) -> dict[str, Any]:
    cfg = contract or load_verification_contract()
    shader_file = repo_root / cfg.crystal_shader_path
    res: dict[str, Any] = {
        "ok": True,
        "path": cfg.crystal_shader_path,
        "expected_sha256": cfg.crystal_shader_sha256,
        "actual_sha256": "",
        "errors": [],
    }
    if not shader_file.is_file():
        res["ok"] = False
        res["errors"].append(f"缺少受保护着色器: {shader_file}")
        return res

    digest = sha256_file(shader_file)
    res["actual_sha256"] = digest
    if digest != cfg.crystal_shader_sha256:
        res["ok"] = False
        res["errors"].append(
            f"受保护着色器 {cfg.crystal_shader_path} SHA-256 校验失败: "
            f"实际 {digest} != 锁定 {cfg.crystal_shader_sha256}"
        )
    return res


def verify_source_contract(
    repo_root: Path,
    version: str,
    contract: VerificationContract | None = None,
) -> dict[str, Any]:
    cfg = contract or load_verification_contract()
    res: dict[str, Any] = {"ok": True, "errors": []}

    cmake = repo_root / "Cpp" / "island-core" / "CMakeLists.txt"
    if not cmake.is_file():
        res["ok"] = False
        res["errors"].append(f"缺少 CMakeLists.txt: {cmake}")
    else:
        txt = cmake.read_text(encoding="utf-8", errors="replace")
        m = re.search(r"project\(\s*island_core\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)", txt)
        cmake_ver = m.group(1) if m else ""
        res["cmake_version"] = cmake_ver
        base_ver = version.split("-")[0]
        if cmake_ver != base_ver:
            res["ok"] = False
            res["errors"].append(f"CMakeLists.txt 版本 ({cmake_ver}) 与目标版本 ({base_ver}) 不一致")

    shader_res = verify_crystal_shader(repo_root, cfg)
    if shader_res["actual_sha256"]:
        res["crystal_hlsl_sha256"] = shader_res["actual_sha256"]
    if not shader_res["ok"]:
        res["ok"] = False
        res["errors"].extend(shader_res["errors"])

    return res


def verify_runtime_layout(
    runtime: Path,
    contract: VerificationContract | None = None,
) -> dict[str, Any]:
    cfg = contract or load_verification_contract()
    res: dict[str, Any] = {"ok": True, "errors": [], "binaries": {}}
    if not runtime.is_dir():
        return {"ok": False, "errors": [f"运行时目录不存在: {runtime}"], "binaries": {}}

    found_bins = {
        p.name
        for p in runtime.iterdir()
        if p.is_file() and p.suffix.lower() in {".exe", ".dll"}
    }
    missing = sorted(cfg.required_binaries - found_bins)
    extra = sorted(found_bins - cfg.required_binaries)
    forbidden = sorted(b for b in found_bins if b.lower() in cfg.forbidden_binaries)

    if missing:
        res["ok"] = False
        res["errors"].append(f"缺少正式二进制: {', '.join(missing)}")
    if forbidden:
        res["ok"] = False
        res["errors"].append(f"发现禁止的旧架构或调试二进制: {', '.join(forbidden)}")
    if extra:
        res["ok"] = False
        res["errors"].append(f"根目录存在非白名单二进制: {', '.join(extra)}")

    for name in sorted(cfg.required_binaries & found_bins):
        p = runtime / name
        size = p.stat().st_size
        if size <= 0:
            res["ok"] = False
            res["errors"].append(f"二进制文件为空: {name}")
        res["binaries"][name] = {"size": size, "sha256": sha256_file(p)}

    for rel in cfg.required_runtime_paths:
        target = runtime / rel
        if not target.exists():
            res["ok"] = False
            res["errors"].append(f"缺少必需随包资源: {rel}")

    if cfg.require_wav_in_sounds:
        sounds_dir = runtime / "Assets" / "Sounds"
        if sounds_dir.is_dir() and not any(sounds_dir.glob("*.wav")):
            res["ok"] = False
            res["errors"].append("Assets/Sounds 目录缺少 .wav 音频资源")

    data_dir = runtime / "Data"
    if data_dir.is_dir():
        leaked = [
            p.relative_to(runtime).as_posix()
            for p in data_dir.rglob("*")
            if p.is_file() and p.suffix.lower() in cfg.leaked_data_extensions
        ]
        if leaked:
            res["ok"] = False
            res["errors"].append(f"检测到私有数据文件泄漏: {', '.join(leaked[:8])}")

    return res


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="DotIsle 统一验证契约 CLI")
    parser.add_argument(
        "--contract",
        type=Path,
        default=DEFAULT_CONTRACT_PATH,
        help="验证契约 JSON 路径（默认 tools/verification_contract.json）",
    )
    sub = parser.add_subparsers(dest="command", required=True)

    p_shader = sub.add_parser("verify-shader", help="校验受保护 crystal.hlsl 的 SHA-256 锁")
    p_shader.add_argument("--repo", type=Path, default=Path("."), help="仓库根目录")

    p_runtime = sub.add_parser("verify-runtime", help="校验运行时目录的二进制与必需随包资源契约")
    p_runtime.add_argument("--runtime", type=Path, required=True, help="运行时目录路径")

    return parser


def main(argv: list[str] | None = None) -> int:
    configure_utf8_io()
    args = build_arg_parser().parse_args(argv)
    contract = load_verification_contract(args.contract.resolve())

    if args.command == "verify-shader":
        res = verify_crystal_shader(args.repo.resolve(), contract)
        print(f"CRYSTAL_SHA256={res['actual_sha256']}")
        if not res["ok"]:
            for err in res["errors"]:
                print(err, file=sys.stderr)
            return 1
        return 0

    if args.command == "verify-runtime":
        res = verify_runtime_layout(args.runtime.resolve(), contract)
        print(json.dumps(res, ensure_ascii=False, indent=2))
        return 0 if res["ok"] else 1

    return 2


if __name__ == "__main__":
    raise SystemExit(main())
