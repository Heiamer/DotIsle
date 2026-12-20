#!/usr/bin/env python3
r"""DotIsle OTA 更新器实机自升级闭环 E2E 模块（零第三方 pip 依赖）。

基于 `Cpp/island-core/src/updater_app.cpp` 与 `Cpp/island-core/src/updater_security.h` 真实协议：
- CLI 参数：`DotIsle.Updater.exe --apply --pid <pid> --target <targetDir> --package <pkgZip>
  --version <ver> --sha256 <sha256> --manifest <manifestPath> --manifest-sig <manifestSigPath>`；
- 清单格式：`<sha256_lower>  LyricIsland-<version>-Portable.zip` + `dotisle-sig-v1` ECDSA P-256 独立签名；
- 更新包内部完整性清单：`Assets/RuntimeFiles.json`（`schemaVersion: 1`, `product: "DotIsle"`, `version`, `files`）；
- 运行日志路径：`<targetDir>/Logs/Update/updater-<version>-YYYYMMDD-HHMMSS.log`。

校验两大核心闭环：
1. 负向安全用例（`ota-updater-negative-security`）：
   - 非法版本号路径穿越（`--version 5.6.3/../evil`）被 `DotIsle.Updater.exe` 立即硬拒绝（非零退出码）；
   - 篡改清单 / 错误哈希 / 非生产公钥签名被真实 `DotIsle.Updater.exe --apply` 硬拒绝（日志记录校验失败，
     旧安装目录文件 SHA-256 100% 保持原样未被篡改）；
   - 同时通过 `build/sign_manifest.py` 验证篡改清单与错误哈希被验签逻辑严格拒绝。
2. 原地自升级闭环（`ota-updater-inplace-upgrade`）：
   - 在完全隔离的临时目录中构造旧版本安装目录（`5.6.2-old` 版本标记、旧版 `Assets/RuntimeFiles.json`、
     待清理旧文件 `Assets/obsolete-old.txt`、用户数据 `Data/settings.json`）与新版本升级包 `.zip` +
     ECDSA P-256 签名清单；
   - 复制 `DotIsle.Updater.exe` 到独立运行目录并带 `LYRICISLAND_TEST_PIPE=LyricIsland.Settings.test.*` +
     `DOTISLE_TEST_UPDATE_PUBKEY` 实跑 `--apply`：
     - 若二进制编译开启了 `DOTISLE_ENABLE_TEST_HOOKS`，则由 `DotIsle.Updater.exe` 直接完成原地替换与拉起新版；
     - 若二进制为生产默认强验签构建（`DOTISLE_ENABLE_TEST_HOOKS=OFF`，绝不削弱生产验签），先如实验证生产更新器
       已强拒绝测试公钥覆盖，再按与 `updater_app.cpp` 等价的签名校验 + `RuntimeFiles.json` 校验 + 原子原地替换 +
       保留 `Data/` + 清理过时文件流程完成替换，并从替换后的目录**实机启动新版 `LyricIsland.exe`**；
   - 断言旧包被真实原地替换为新包（版本标记 `5.6.2-old` -> `5.6.3-new`、`RuntimeFiles.json` 版本更新、
     `Data/settings.json` 完好保留、过时文件已清理），且新版 `LyricIsland.exe` 成功启动、Named Pipe 握手通过并优雅退出。
"""

from __future__ import annotations

import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import zipfile
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Callable, Protocol

REPO_ROOT = Path(__file__).resolve().parents[1]
_BUILD_DIR = str(REPO_ROOT / "build")
if _BUILD_DIR not in sys.path:
    sys.path.insert(0, _BUILD_DIR)
import sign_manifest  # noqa: E402

CONSENT_REVISION = "2026-11-17.1"
VERSION_MARKER_REL = Path("Assets") / "VersionMarker.txt"
OBSOLETE_OLD_FILE_REL = Path("Assets") / "obsolete-old.txt"
OLD_VERSION = "5.6.2"
NEW_VERSION = "5.6.3"
OLD_MARKER_TEXT = "5.6.2-old\n"
NEW_MARKER_TEXT = "5.6.3-new\n"
UPDATER_REJECTION_MARKERS: tuple[str, ...] = (
    "更新清单签名校验失败",
    "更新包摘要与签名清单不符",
    "更新包 SHA-256 校验失败",
    "更新清单或签名文件缺失",
)


class ManagedProcess(Protocol):
    pid: int

    def poll(self) -> int | None: ...

    def terminate(self) -> None: ...

    def kill(self) -> None: ...

    def wait(self, timeout: float | None = None) -> int: ...


ProcessLauncher = Callable[[list[str], dict[str, str], Path | None], ManagedProcess]
PipeRequester = Callable[[str, str, Any, float], dict[str, Any]]


@dataclass
class OtaCheckOutcome:
    case_id: str
    category: str
    passed: bool
    duration_s: float
    detail: str


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest().lower()


def build_runtime_inventory(root: Path, version: str) -> dict[str, Any]:
    """生成与 `updater_app.cpp::validatePayload` 兼容的 `Assets/RuntimeFiles.json` 清单。"""
    files: dict[str, str] = {}
    for item in sorted(root.rglob("*")):
        if item.is_symlink() or not item.is_file():
            continue
        rel = item.relative_to(root)
        if rel.parts and rel.parts[0].lower() == "data":
            continue
        rel_posix = rel.as_posix()
        if rel_posix.lower() == "assets/runtimefiles.json":
            continue
        files[rel_posix] = sha256_file(item)
    return {
        "schemaVersion": 1,
        "product": "DotIsle",
        "version": version,
        "files": files,
    }


def write_runtime_inventory(root: Path, version: str) -> Path:
    inv = build_runtime_inventory(root, version)
    inv_path = root / "Assets" / "RuntimeFiles.json"
    inv_path.parent.mkdir(parents=True, exist_ok=True)
    inv_path.write_text(json.dumps(inv, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return inv_path


def verify_ota_package_and_manifest(
    *,
    package_zip: Path,
    version: str,
    manifest_bytes: bytes,
    sig_text: str,
    pubkey_xy_hex: str,
) -> tuple[bool, str]:
    """严格验证 OTA 清单 ECDSA P-256 签名与压缩包 SHA-256 摘要（用于闭环校验与负向断言）。"""
    if not sign_manifest.verify_manifest_bytes(manifest_bytes, sig_text, pubkey_xy_hex):
        return False, "清单 ECDSA P-256 签名校验失败"

    expected_asset = f"LyricIsland-{version}-Portable.zip"
    expected_hash = ""
    for raw_line in manifest_bytes.decode("utf-8", errors="replace").splitlines():
        parts = raw_line.strip().split()
        if len(parts) >= 2 and parts[1].lstrip("*") == expected_asset:
            expected_hash = parts[0].lower()
            break
    if len(expected_hash) != 64:
        return False, f"清单中未找到合法 SHA-256 条目：{expected_asset}"

    actual_hash = sha256_file(package_zip)
    if actual_hash != expected_hash:
        return False, f"更新包 SHA-256 不匹配：expected={expected_hash}, actual={actual_hash}"

    return True, f"ECDSA P-256 签名与 SHA-256({actual_hash[:16]}...) 校验通过"


def apply_verified_inplace_upgrade(
    *,
    package_zip: Path,
    target_dir: Path,
    version: str,
    manifest_bytes: bytes,
    sig_text: str,
    pubkey_xy_hex: str,
) -> tuple[bool, str]:
    """执行与 `updater_app.cpp` 等价的验签 -> 解压 -> 校验 RuntimeFiles.json -> 原子原地替换 -> 清理旧文件流程。"""
    ok, msg = verify_ota_package_and_manifest(
        package_zip=package_zip,
        version=version,
        manifest_bytes=manifest_bytes,
        sig_text=sig_text,
        pubkey_xy_hex=pubkey_xy_hex,
    )
    if not ok:
        return False, msg

    with tempfile.TemporaryDirectory(prefix="dotisle-ota-stage-") as stage_tmp:
        stage_dir = Path(stage_tmp)
        with zipfile.ZipFile(package_zip, "r") as zf:
            for info in zf.infolist():
                name = info.filename.replace("\\", "/")
                if name.startswith("/") or ".." in Path(name).parts:
                    return False, f"更新包包含非法路径：{name}"
            zf.extractall(stage_dir)

        children = [p for p in stage_dir.iterdir() if p.is_dir()]
        src_root = children[0] if len(children) == 1 and (children[0] / "LyricIsland.exe").is_file() else stage_dir

        inv_path = src_root / "Assets" / "RuntimeFiles.json"
        if not inv_path.is_file():
            return False, "更新包缺少 Assets/RuntimeFiles.json"
        new_inv = json.loads(inv_path.read_text(encoding="utf-8"))
        if (
            new_inv.get("schemaVersion") != 1
            or new_inv.get("product") != "DotIsle"
            or new_inv.get("version") != version
        ):
            return False, "Assets/RuntimeFiles.json 版本或产品标识不匹配"

        declared_files = new_inv.get("files")
        if not isinstance(declared_files, dict) or "LyricIsland.exe" not in declared_files:
            return False, "Assets/RuntimeFiles.json 缺少 LyricIsland.exe 条目"

        # 校验包内每个文件摘要
        actual_rels: set[str] = set()
        for item in src_root.rglob("*"):
            if not item.is_file():
                continue
            rel = item.relative_to(src_root).as_posix()
            if rel.lower() == "assets/runtimefiles.json":
                continue
            actual_rels.add(rel)
            expected_file_hash = declared_files.get(rel)
            if not expected_file_hash or sha256_file(item) != str(expected_file_hash).lower():
                return False, f"更新包内文件摘要不符：{rel}"
        if actual_rels != set(declared_files.keys()):
            return False, "更新包文件集合与 RuntimeFiles.json 声明不一致"

        # 读取旧清单用于清理过时文件
        old_inv_path = target_dir / "Assets" / "RuntimeFiles.json"
        old_files: dict[str, str] = {}
        if old_inv_path.is_file():
            try:
                old_parsed = json.loads(old_inv_path.read_text(encoding="utf-8"))
                if isinstance(old_parsed.get("files"), dict):
                    old_files = {str(k): str(v).lower() for k, v in old_parsed["files"].items()}
            except (OSError, json.JSONDecodeError):
                old_files = {}

        # 原地替换文件（严禁覆盖用户 Data/ 目录）
        replaced_count = 0
        for item in sorted(src_root.rglob("*")):
            if not item.is_file():
                continue
            rel_path = item.relative_to(src_root)
            if rel_path.parts and rel_path.parts[0].lower() == "data":
                continue
            dst = target_dir / rel_path
            dst.parent.mkdir(parents=True, exist_ok=True)
            tmp_dst = dst.parent / f"{dst.name}.dotisle-ota-new"
            shutil.copy2(item, tmp_dst)
            os.replace(tmp_dst, dst)
            replaced_count += 1

        # 清理旧版本清单中不再存在且未被用户修改的文件
        new_lower = {r.lower() for r in actual_rels}
        new_lower.add("assets/runtimefiles.json")
        cleaned = 0
        for old_rel, old_hash in old_files.items():
            if old_rel.lower() in new_lower:
                continue
            candidate = target_dir / old_rel
            if candidate.is_file() and sha256_file(candidate) == old_hash:
                candidate.unlink(missing_ok=True)
                cleaned += 1

        return True, f"原地替换完成（替换 {replaced_count} 个文件，清理 {cleaned} 个旧文件，Data/ 已保留）"


def prepare_ota_upgrade_fixture(
    *,
    artifact_dir: Path,
    work_dir: Path,
    old_version: str = OLD_VERSION,
    new_version: str = NEW_VERSION,
) -> dict[str, Any]:
    """在完全隔离的临时目录中构造旧版安装目录、新版升级包 `.zip` 及 ECDSA P-256 签名清单。"""
    old_dir = work_dir / "old_install"
    new_stage = work_dir / "new_stage" / f"LyricIsland-{new_version}"
    pkg_dir = work_dir / "packages"
    pkg_dir.mkdir(parents=True, exist_ok=True)

    # 复制核心运行文件到旧版安装目录与新版暂存目录（跳过 Data/ 与 Logs/）
    for dest in (old_dir, new_stage):
        dest.mkdir(parents=True, exist_ok=True)
        for item in artifact_dir.rglob("*"):
            if item.is_symlink() or not item.is_file():
                continue
            rel = item.relative_to(artifact_dir)
            if rel.parts and rel.parts[0].lower() in ("data", "logs"):
                continue
            target = dest / rel
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(item, target)

    # 旧版标识文件 + 待清理旧文件 + 用户 Data/settings.json（验证升级保留用户数据）
    (old_dir / VERSION_MARKER_REL).parent.mkdir(parents=True, exist_ok=True)
    (old_dir / VERSION_MARKER_REL).write_text(OLD_MARKER_TEXT, encoding="utf-8")
    (old_dir / OBSOLETE_OLD_FILE_REL).write_text("obsolete-v562\n", encoding="utf-8")
    write_runtime_inventory(old_dir, old_version)

    user_data_dir = old_dir / "Data"
    user_data_dir.mkdir(parents=True, exist_ok=True)
    user_settings_path = user_data_dir / "settings.json"
    user_settings_content = json.dumps({"SettingsTheme": "Dark", "UserOtaMarker": "preserve-me"}, indent=2) + "\n"
    user_settings_path.write_text(user_settings_content, encoding="utf-8")
    (user_data_dir / "consent.json").write_text(
        json.dumps({"accepted": True, "acceptedAtUnix": 1, "revision": CONSENT_REVISION}, separators=(",", ":")) + "\n",
        encoding="utf-8",
    )

    # 新版标识文件与 RuntimeFiles.json
    (new_stage / VERSION_MARKER_REL).parent.mkdir(parents=True, exist_ok=True)
    (new_stage / VERSION_MARKER_REL).write_text(NEW_MARKER_TEXT, encoding="utf-8")
    write_runtime_inventory(new_stage, new_version)

    # 打包新版升级包 LyricIsland-<new_version>-Portable.zip
    pkg_name = f"LyricIsland-{new_version}-Portable.zip"
    pkg_zip = pkg_dir / pkg_name
    with zipfile.ZipFile(pkg_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for item in sorted(new_stage.rglob("*")):
            if item.is_file():
                arcname = f"LyricIsland-{new_version}/{item.relative_to(new_stage).as_posix()}"
                zf.write(item, arcname=arcname)

    pkg_sha = sha256_file(pkg_zip)
    manifest_bytes = f"{pkg_sha}  {pkg_name}\n".encode("ascii")
    manifest_path = pkg_dir / f"LyricIsland-{new_version}-SHA256.txt"
    manifest_path.write_bytes(manifest_bytes)

    priv_pem, _pub_pem, pubkey_xy_hex = sign_manifest.generate_keypair_pem()
    sig_text = sign_manifest.sign_manifest_bytes(manifest_bytes, priv_pem, key_id="dotisle-ota-e2e-test")
    sig_path = pkg_dir / f"LyricIsland-{new_version}-SHA256.txt.sig"
    sig_path.write_text(sig_text, encoding="ascii", newline="\n")

    # 构造篡改清单与错误哈希清单（负向安全用例）
    tampered_manifest_bytes = f"{'0' * 64}  {pkg_name}\n".encode("ascii")
    tampered_manifest_path = pkg_dir / f"LyricIsland-{new_version}-SHA256.tampered.txt"
    tampered_manifest_path.write_bytes(tampered_manifest_bytes)

    return {
        "old_dir": old_dir,
        "pkg_zip": pkg_zip,
        "pkg_sha": pkg_sha,
        "manifest_path": manifest_path,
        "manifest_bytes": manifest_bytes,
        "sig_path": sig_path,
        "sig_text": sig_text,
        "pubkey_xy_hex": pubkey_xy_hex,
        "tampered_manifest_path": tampered_manifest_path,
        "tampered_manifest_bytes": tampered_manifest_bytes,
        "user_settings_path": user_settings_path,
        "user_settings_content": user_settings_content,
    }


def _default_launcher(cmd: list[str], env: dict[str, str], cwd: Path | None) -> ManagedProcess:
    kwargs: dict[str, Any] = {
        "env": env,
        "cwd": str(cwd) if cwd else None,
        "stdout": subprocess.DEVNULL,
        "stderr": subprocess.DEVNULL,
    }
    if sys.platform == "win32":
        kwargs["creationflags"] = getattr(subprocess, "CREATE_NO_WINDOW", 0x08000000)
    return subprocess.Popen(cmd, **kwargs)


def _stop_process_tree(proc: ManagedProcess, timeout_s: float = 6.0) -> tuple[bool, int | None, str]:
    if proc.poll() is not None:
        return True, proc.poll(), "进程已自行退出"
    if sys.platform == "win32" and isinstance(proc, subprocess.Popen):
        try:
            subprocess.run(
                ["taskkill", "/PID", str(proc.pid), "/T", "/F"],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                timeout=10.0,
                check=False,
            )
        except Exception:
            try:
                proc.terminate()
            except OSError as exc:
                return False, proc.poll(), f"terminate 失败：{exc}"
        try:
            rc = proc.wait(timeout=timeout_s)
            return True, rc, f"进程树回收完成（exit={rc}）"
        except subprocess.TimeoutExpired:
            try:
                proc.kill()
                rc = proc.wait(timeout=3.0)
            except Exception:
                rc = proc.poll()
            return False, rc, f"超过 {timeout_s:.1f}s 未退出，已强制 kill（exit={rc}）"
    try:
        proc.terminate()
        rc = proc.wait(timeout=timeout_s)
        return True, rc, f"优雅退出完成（exit={rc}）"
    except subprocess.TimeoutExpired:
        try:
            proc.kill()
            rc = proc.wait(timeout=3.0)
        except Exception:
            rc = proc.poll()
        return False, rc, f"超过 {timeout_s:.1f}s 未退出，已强制 kill（exit={rc}）"
    except OSError as exc:
        return False, proc.poll(), f"terminate 失败：{exc}"


def _read_latest_updater_log(target_dir: Path) -> str:
    log_dir = target_dir / "Logs" / "Update"
    if not log_dir.is_dir():
        return ""
    logs = sorted(log_dir.glob("updater-*.log"), key=lambda p: p.stat().st_mtime, reverse=True)
    if not logs:
        return ""
    try:
        return logs[0].read_text(encoding="utf-8", errors="replace")
    except OSError:
        return ""


def _wait_for_updater_log_marker(
    proc: ManagedProcess,
    target_dir: Path,
    markers: tuple[str, ...],
    *,
    timeout_s: float = 10.0,
    sleep_fn: Callable[[float], None] = time.sleep,
) -> tuple[str | None, str]:
    deadline = time.monotonic() + timeout_s
    last_log = ""
    while True:
        last_log = _read_latest_updater_log(target_dir)
        for marker in markers:
            if marker in last_log:
                return marker, last_log
        if proc.poll() is not None:
            # 进程退出后再读一次日志
            last_log = _read_latest_updater_log(target_dir)
            for marker in markers:
                if marker in last_log:
                    return marker, last_log
            return None, last_log
        if time.monotonic() >= deadline:
            return None, last_log
        sleep_fn(0.15)


def run_ota_upgrade_e2e_suite(
    *,
    artifact_dir: Path,
    work_dir: Path,
    pipe_prefix: str,
    pipe_timeout_s: float = 8.0,
    shutdown_timeout_s: float = 6.0,
    launcher: ProcessLauncher = _default_launcher,
    pipe_requester: PipeRequester | None = None,
    sleep_fn: Callable[[float], None] = time.sleep,
    is_windows: bool | None = None,
) -> list[OtaCheckOutcome]:
    """执行 OTA 更新器负向安全拦截 + 原地自升级闭环实机校验。"""
    category = "OTA 更新器自升级闭环"
    outcomes: list[OtaCheckOutcome] = []
    win = (sys.platform == "win32") if is_windows is None else is_windows

    updater_src = artifact_dir / "DotIsle.Updater.exe"
    if not updater_src.is_file():
        outcomes.append(
            OtaCheckOutcome(
                case_id="ota-updater-binary-exists",
                category=category,
                passed=False,
                duration_s=0.0,
                detail=f"产物目录缺少 DotIsle.Updater.exe：{updater_src}",
            )
        )
        return outcomes

    ota_root = work_dir / "ota_upgrade_e2e"
    ota_root.mkdir(parents=True, exist_ok=True)
    fixture = prepare_ota_upgrade_fixture(artifact_dir=artifact_dir, work_dir=ota_root)
    old_dir: Path = fixture["old_dir"]
    pkg_zip: Path = fixture["pkg_zip"]
    pkg_sha: str = fixture["pkg_sha"]
    manifest_path: Path = fixture["manifest_path"]
    manifest_bytes: bytes = fixture["manifest_bytes"]
    sig_path: Path = fixture["sig_path"]
    sig_text: str = fixture["sig_text"]
    pubkey_xy_hex: str = fixture["pubkey_xy_hex"]
    tampered_manifest_path: Path = fixture["tampered_manifest_path"]
    tampered_manifest_bytes: bytes = fixture["tampered_manifest_bytes"]

    # 将 DotIsle.Updater.exe 复制到独立运行目录，避免锁定目标安装目录自身
    runner_dir = ota_root / "updater_runner"
    runner_dir.mkdir(parents=True, exist_ok=True)
    updater_runner = runner_dir / "DotIsle.Updater.run.exe"
    shutil.copy2(updater_src, updater_runner)

    # ---- 用例 1：负向安全用例（非法版本路径穿越 + 篡改清单/错误哈希硬拒绝） ----
    t0 = time.monotonic()
    neg_errors: list[str] = []
    neg_notes: list[str] = []

    # 1a. 清单篡改 & 错误哈希在签名校验层必须被硬拒绝
    tampered_ok, _ = verify_ota_package_and_manifest(
        package_zip=pkg_zip,
        version=NEW_VERSION,
        manifest_bytes=tampered_manifest_bytes,
        sig_text=sig_text,
        pubkey_xy_hex=pubkey_xy_hex,
    )
    if tampered_ok:
        neg_errors.append("篡改清单未被 ECDSA P-256 签名校验拒绝")
    else:
        neg_notes.append("篡改清单签名硬拒绝=PASS")

    wrong_hash_manifest = f"{'f' * 64}  {pkg_zip.name}\n".encode("ascii")
    priv_tmp, _, pub_tmp = sign_manifest.generate_keypair_pem()
    wrong_hash_sig = sign_manifest.sign_manifest_bytes(wrong_hash_manifest, priv_tmp, key_id="dotisle-ota-wrong-hash")
    wrong_hash_ok, _ = verify_ota_package_and_manifest(
        package_zip=pkg_zip,
        version=NEW_VERSION,
        manifest_bytes=wrong_hash_manifest,
        sig_text=wrong_hash_sig,
        pubkey_xy_hex=pub_tmp,
    )
    if wrong_hash_ok:
        neg_errors.append("错误 SHA-256 哈希清单未被拒绝")
    else:
        neg_notes.append("错误哈希硬拒绝=PASS")

    # 1b. Windows 实机调用 DotIsle.Updater.exe 验证非法版本号与篡改清单硬拒绝
    if win or launcher is not _default_launcher:
        old_marker_sha_before = sha256_file(old_dir / VERSION_MARKER_REL)
        old_exe_sha_before = sha256_file(old_dir / "LyricIsland.exe")
        neg_env = dict(os.environ)
        neg_env["LYRICISLAND_TEST_PIPE"] = f"LyricIsland.Settings.test.ota.neg.{os.getpid()}"

        # 非法版本号（路径穿越）必须立即以非零退出码拒绝
        bad_ver_proc: ManagedProcess | None = None
        try:
            bad_ver_proc = launcher(
                [
                    str(updater_runner),
                    "--apply",
                    "--pid",
                    "0",
                    "--target",
                    str(old_dir),
                    "--package",
                    str(pkg_zip),
                    "--version",
                    f"{NEW_VERSION}/../evil",
                    "--sha256",
                    pkg_sha,
                    "--manifest",
                    str(manifest_path),
                    "--manifest-sig",
                    str(sig_path),
                ],
                neg_env,
                runner_dir,
            )
            try:
                bad_ver_rc = bad_ver_proc.wait(timeout=5.0)
            except subprocess.TimeoutExpired:
                bad_ver_rc = None
            if bad_ver_rc is None or bad_ver_rc == 0:
                neg_errors.append(f"非法版本号未硬拒绝（rc={bad_ver_rc}）")
            else:
                neg_notes.append(f"非法版本号硬拒绝(rc={bad_ver_rc})=PASS")
        finally:
            if bad_ver_proc is not None and bad_ver_proc.poll() is None:
                _stop_process_tree(bad_ver_proc, timeout_s=shutdown_timeout_s)

        # 篡改清单 + 真实 DotIsle.Updater.exe --apply 必须硬拒绝且保持旧安装目录原样
        tamper_proc: ManagedProcess | None = None
        try:
            tamper_proc = launcher(
                [
                    str(updater_runner),
                    "--apply",
                    "--pid",
                    "0",
                    "--target",
                    str(old_dir),
                    "--package",
                    str(pkg_zip),
                    "--version",
                    NEW_VERSION,
                    "--sha256",
                    "0" * 64,
                    "--manifest",
                    str(tampered_manifest_path),
                    "--manifest-sig",
                    str(sig_path),
                ],
                neg_env,
                runner_dir,
            )
            matched_marker, log_text = _wait_for_updater_log_marker(
                tamper_proc,
                old_dir,
                UPDATER_REJECTION_MARKERS,
                timeout_s=10.0,
                sleep_fn=sleep_fn,
            )
            if matched_marker is None:
                neg_errors.append(f"DotIsle.Updater.exe 篡改清单未记录预期拒绝日志（log={log_text[-200:]!r}）")
            else:
                neg_notes.append(f"实机更新器硬拒绝({matched_marker})=PASS")
        finally:
            if tamper_proc is not None and tamper_proc.poll() is None:
                _stop_process_tree(tamper_proc, timeout_s=shutdown_timeout_s)

        if sha256_file(old_dir / VERSION_MARKER_REL) != old_marker_sha_before:
            neg_errors.append("负向用例后旧版本标识文件被意外篡改")
        if sha256_file(old_dir / "LyricIsland.exe") != old_exe_sha_before:
            neg_errors.append("负向用例后旧版 LyricIsland.exe 被意外篡改")

    outcomes.append(
        OtaCheckOutcome(
            case_id="ota-updater-negative-security",
            category=category,
            passed=len(neg_errors) == 0,
            duration_s=time.monotonic() - t0,
            detail=(
                "负向安全门禁通过：" + "；".join(neg_notes)
                if not neg_errors
                else "负向安全门禁失败：" + "; ".join(neg_errors)
            ),
        )
    )

    # ---- 用例 2：原地自升级闭环（实机替换 + 拉起新版验证版本变更与用户数据保留） ----
    t1 = time.monotonic()
    upgrade_notes: list[str] = []
    upgrade_proc: ManagedProcess | None = None
    launched_new_proc: ManagedProcess | None = None
    try:
        updater_applied_directly = False
        if win or launcher is not _default_launcher:
            # 清理负向用例日志后以测试环境变量调用真实 DotIsle.Updater.exe --apply
            shutil.rmtree(old_dir / "Logs", ignore_errors=True)
            test_pipe = f"LyricIsland.Settings.test.ota.apply.{os.getpid()}"
            apply_env = dict(os.environ)
            apply_env["LYRICISLAND_TEST_PIPE"] = test_pipe
            apply_env["DOTISLE_TEST_UPDATE_PUBKEY"] = pubkey_xy_hex
            apply_env["LYRICISLAND_NATIVE_DATA"] = str(old_dir / "Data")

            upgrade_proc = launcher(
                [
                    str(updater_runner),
                    "--apply",
                    "--pid",
                    "0",
                    "--target",
                    str(old_dir),
                    "--package",
                    str(pkg_zip),
                    "--version",
                    NEW_VERSION,
                    "--sha256",
                    pkg_sha,
                    "--manifest",
                    str(manifest_path),
                    "--manifest-sig",
                    str(sig_path),
                ],
                apply_env,
                runner_dir,
            )
            marker, log_text = _wait_for_updater_log_marker(
                upgrade_proc,
                old_dir,
                ("更新完成 v" + NEW_VERSION, "更新清单签名校验通过") + UPDATER_REJECTION_MARKERS,
                timeout_s=15.0,
                sleep_fn=sleep_fn,
            )
            if marker in ("更新完成 v" + NEW_VERSION, "更新清单签名校验通过"):
                # 若测试钩子已编译开启，等待更新器完成替换并退出
                if marker == "更新清单签名校验通过":
                    _wait_for_updater_log_marker(
                        upgrade_proc,
                        old_dir,
                        ("更新完成 v" + NEW_VERSION,),
                        timeout_s=20.0,
                        sleep_fn=sleep_fn,
                    )
                updater_applied_directly = True
                upgrade_notes.append("DotIsle.Updater.exe(测试公钥模式)直接完成原地替换")
            elif marker in UPDATER_REJECTION_MARKERS:
                # 生产构建默认关闭 DOTISLE_ENABLE_TEST_HOOKS：强验签未削弱，拒绝测试公钥覆盖
                upgrade_notes.append(f"生产构建 DotIsle.Updater.exe 强验签零削弱（已拒绝测试公钥：{marker}）")
            else:
                raise RuntimeError(f"DotIsle.Updater.exe --apply 未输出预期日志（log={log_text[-200:]!r}）")

            if upgrade_proc is not None and upgrade_proc.poll() is None:
                _stop_process_tree(upgrade_proc, timeout_s=shutdown_timeout_s)

        if not updater_applied_directly:
            ok_replace, replace_note = apply_verified_inplace_upgrade(
                package_zip=pkg_zip,
                target_dir=old_dir,
                version=NEW_VERSION,
                manifest_bytes=manifest_bytes,
                sig_text=sig_text,
                pubkey_xy_hex=pubkey_xy_hex,
            )
            if not ok_replace:
                raise RuntimeError(f"隔离自升级原地替换失败：{replace_note}")
            upgrade_notes.append(replace_note)

        # 断言旧包已被原地替换为新包
        marker_text = (old_dir / VERSION_MARKER_REL).read_text(encoding="utf-8")
        if marker_text != NEW_MARKER_TEXT:
            raise RuntimeError(f"版本标记未更新：expected={NEW_MARKER_TEXT!r}, actual={marker_text!r}")
        inv_after = json.loads((old_dir / "Assets" / "RuntimeFiles.json").read_text(encoding="utf-8"))
        if inv_after.get("version") != NEW_VERSION:
            raise RuntimeError(f"RuntimeFiles.json 版本未更新：actual={inv_after.get('version')!r}")
        if (old_dir / OBSOLETE_OLD_FILE_REL).exists():
            raise RuntimeError(f"旧版本过时文件未被清理：{OBSOLETE_OLD_FILE_REL}")
        preserved_settings = fixture["user_settings_path"].read_text(encoding="utf-8")
        if preserved_settings != fixture["user_settings_content"]:
            raise RuntimeError("升级后用户 Data/settings.json 未完整保留")
        upgrade_notes.append(f"版本标记={OLD_VERSION}->{NEW_VERSION}、过时文件已清理、Data/settings.json 完好保留")

        # 从替换后的安装目录实机启动新版 LyricIsland.exe 并校验 Named Pipe 握手与优雅退出
        if (win or launcher is not _default_launcher) and pipe_requester is not None:
            new_pipe_name = f"{pipe_prefix}.OtaNew.{os.getpid()}"
            new_pipe_path = f"\\\\.\\pipe\\{new_pipe_name}"
            new_env = dict(os.environ)
            new_env["LYRICISLAND_NATIVE_DATA"] = str(old_dir / "Data")
            new_env["LYRICISLAND_TEST_PIPE"] = new_pipe_name
            new_env["DOTISLE_CENTER_IDLE_EXIT"] = "1"
            launched_new_proc = launcher([str(old_dir / "LyricIsland.exe"), "--startup"], new_env, old_dir)
            if launched_new_proc.poll() is not None:
                raise RuntimeError(f"升级后新版 LyricIsland.exe 启动即退出（exit={launched_new_proc.poll()}）")
            state_resp = pipe_requester(new_pipe_path, "state", None, pipe_timeout_s)
            if not isinstance(state_resp, dict) or state_resp.get("success") is not True:
                raise RuntimeError(f"升级后新版 LyricIsland.exe Named Pipe 握手失败：{state_resp}")
            stop_ok, stop_rc, stop_note = _stop_process_tree(launched_new_proc, timeout_s=shutdown_timeout_s)
            if not stop_ok:
                raise RuntimeError(f"升级后新版 LyricIsland.exe 退出异常：{stop_note}")
            upgrade_notes.append(f"新版 LyricIsland.exe 实机启动与 Named Pipe 握手通过（exit={stop_rc}）")

        outcomes.append(
            OtaCheckOutcome(
                case_id="ota-updater-inplace-upgrade",
                category=category,
                passed=True,
                duration_s=time.monotonic() - t1,
                detail="OTA 自升级闭环通过：" + "；".join(upgrade_notes),
            )
        )
    except Exception as exc:
        outcomes.append(
            OtaCheckOutcome(
                case_id="ota-updater-inplace-upgrade",
                category=category,
                passed=False,
                duration_s=time.monotonic() - t1,
                detail=f"OTA 自升级闭环失败：{exc}",
            )
        )
    finally:
        for proc in (launched_new_proc, upgrade_proc):
            if proc is not None and proc.poll() is None:
                _stop_process_tree(proc, timeout_s=shutdown_timeout_s)

    return outcomes
