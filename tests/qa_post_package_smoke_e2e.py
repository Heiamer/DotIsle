#!/usr/bin/env python3
r"""DotIsle 最终发布压缩包“解压即跑”真机冒烟 E2E 模块（零第三方 pip 依赖）。

核心校验链路：
1. 参考 `windows-cpp-release.yml` 与 `build/e2e_cpp_release.py` 发布归档规范，将当前构建产物目录
   打包为带有唯一顶层目录 `LyricIsland-<version>/` 的真实发布 `.zip`（排除 `Data/` 私有数据目录）；
2. 校验 ZIP 归档内容：
   - 严禁路径穿越、符号链接或历史残留文件（如 `licenses/Yoga-MIT.txt`、历史废弃二进制/库、私有 `Data/*.json|db|log`）；
   - 断言核心文件齐全（`LyricIsland.exe`、`dotisle_core.dll`、`dotisle_desktop.dll`、`Assets/Locales/*.json`、
     `Assets/Fonts/*`，以及按需校验 `LyricIsland.Center.exe`、`DotIsle.Updater.exe`）；
3. 将 `.zip` 解压到一个全新的空白隔离临时目录（不共享原构建目录任何文件/DLL），从解压目录实机启动
   `LyricIsland.exe` 与 `LyricIsland.Center.exe`，验证：
   - 双进程均正常存活且零缺失 DLL/字体/locale 的 `#32770` 异常弹窗；
   - Named Pipe 双向握手、状态查询与配置同步成功；
   - 进程树优雅退出无残留进程。
"""

from __future__ import annotations

import ctypes
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
import time
import zipfile
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Callable, Protocol, Sequence

CONSENT_REVISION = "2026-11-17.1"
DEFAULT_VERSION = "5.6.3"

REQUIRED_CORE_FILES: tuple[str, ...] = (
    "LyricIsland.exe",
    "dotisle_core.dll",
    "dotisle_desktop.dll",
)

CENTER_BINARY_NAME = "LyricIsland.Center.exe"
UPDATER_BINARY_NAME = "DotIsle.Updater.exe"

DESKTOP_DLL_NAME = "dotisle_desktop.dll"
REQUIRED_DESKTOP_DLL_EXPORTS: tuple[str, ...] = (
    "dotisle_desktop_run",
    "dotisle_desktop_snapshot",
    "dotisle_desktop_stop",
    "dotisle_desktop_layout",
    "dotisle_desktop_verify",
    "dotisle_desktop_abi",
    "dotisle_desktop_preview",
)

FONT_EXTENSIONS: frozenset[str] = frozenset({".ttf", ".otf", ".ttc", ".woff", ".woff2"})

DEFAULT_FORBIDDEN_ZIP_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("licenses/Yoga-MIT.txt", re.compile(r"(^|/)licenses/yoga-mit\.txt$", re.IGNORECASE)),
    ("legacy yoga residue", re.compile(r"(^|[._/-])yoga([._-]|core|\.dll|\.lib|\.pdb|\.exe|$)", re.IGNORECASE)),
    ("deprecated native center binary", re.compile(r"center\.native", re.IGNORECASE)),
    ("deprecated controlcenter binary", re.compile(r"controlcenter", re.IGNORECASE)),
    ("debug island_poc binary", re.compile(r"(^|/)island_poc\.exe$", re.IGNORECASE)),
    ("legacy settings binary", re.compile(r"(^|/)lyricisland\.settings\.exe$", re.IGNORECASE)),
    ("legacy updater binary", re.compile(r"(^|/)lyricisland\.updater\.exe$", re.IGNORECASE)),
    ("legacy rust dll", re.compile(r"(^|/)(dotisle_settings|e_sqlite3)\.dll$", re.IGNORECASE)),
)


class ManagedProcess(Protocol):
    pid: int

    def poll(self) -> int | None: ...

    def terminate(self) -> None: ...

    def kill(self) -> None: ...

    def wait(self, timeout: float | None = None) -> int: ...


ProcessLauncher = Callable[[list[str], dict[str, str], Path | None], ManagedProcess]
PipeRequester = Callable[[str, str, Any, float], dict[str, Any]]
DialogChecker = Callable[[int], list[str]]
DllLoader = Callable[[str], Any]


@dataclass
class PostPackageOutcome:
    case_id: str
    category: str
    passed: bool
    duration_s: float
    detail: str


@dataclass
class ZipVerifyResult:
    ok: bool
    top_dir: str = ""
    file_count: int = 0
    errors: list[str] = field(default_factory=list)
    present_binaries: list[str] = field(default_factory=list)


def detect_repo_version(repo_root: Path | None, default: str = DEFAULT_VERSION) -> str:
    if repo_root is None:
        return default
    cmake = repo_root / "Cpp" / "island-core" / "CMakeLists.txt"
    if not cmake.is_file():
        return default
    try:
        text = cmake.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return default
    match = re.search(r"project\(\s*island_core\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)", text)
    return match.group(1) if match else default


def package_release_zip(
    artifact_dir: Path,
    output_zip: Path,
    *,
    version: str = DEFAULT_VERSION,
) -> tuple[Path, int]:
    """将当前构建产物目录按发布结构打包为 `LyricIsland-<version>-Portable.zip`（排除 `Data/`）。"""
    if not artifact_dir.is_dir():
        raise FileNotFoundError(f"产物目录不存在：{artifact_dir}")

    top_prefix = f"LyricIsland-{version}"
    output_zip.parent.mkdir(parents=True, exist_ok=True)
    file_count = 0
    with zipfile.ZipFile(output_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for item in sorted(artifact_dir.rglob("*")):
            if item.is_symlink() or not item.is_file():
                continue
            rel = item.relative_to(artifact_dir)
            if rel.parts and rel.parts[0].lower() == "data":
                continue
            arcname = f"{top_prefix}/{rel.as_posix()}"
            zf.write(item, arcname=arcname)
            file_count += 1
    return output_zip, file_count


def verify_release_zip(
    zip_path: Path,
    *,
    require_center: bool = False,
    expect_updater: bool = False,
    forbidden_patterns: Sequence[tuple[str, re.Pattern[str]]] = DEFAULT_FORBIDDEN_ZIP_PATTERNS,
) -> ZipVerifyResult:
    """校验发布 ZIP 归档结构完整、零路径穿越、零历史残留、关键文件齐全。"""
    if not zip_path.is_file():
        return ZipVerifyResult(ok=False, errors=[f"发布 ZIP 不存在：{zip_path}"])

    errors: list[str] = []
    rel_files: dict[str, int] = {}
    top_dirs: set[str] = set()

    try:
        with zipfile.ZipFile(zip_path, "r") as zf:
            for info in zf.infolist():
                if info.is_dir():
                    continue
                name = info.filename.replace("\\", "/")
                if name.startswith("/") or ".." in Path(name).parts or ":" in name.split("/", 1)[0]:
                    errors.append(f"ZIP 包含不安全路径：{name}")
                    continue
                parts = [p for p in name.split("/") if p]
                if len(parts) < 2:
                    errors.append(f"ZIP 条目缺少统一顶层目录：{name}")
                    continue
                top_dirs.add(parts[0])
                rel = "/".join(parts[1:])
                rel_files[rel] = info.file_size
    except zipfile.BadZipFile as exc:
        return ZipVerifyResult(ok=False, errors=[f"ZIP 文件损坏：{exc}"])

    if not rel_files:
        return ZipVerifyResult(ok=False, errors=["ZIP 归档为空，未包含任何文件"])

    if len(top_dirs) != 1:
        errors.append(f"ZIP 顶层目录不唯一：{sorted(top_dirs)}")
    top_dir = next(iter(top_dirs)) if top_dirs else ""

    # 1. 历史残留与私有数据泄漏检查
    for rel in sorted(rel_files):
        lower = rel.lower()
        if lower.startswith("data/") and lower.endswith((".json", ".db", ".log", ".sqlite")):
            errors.append(f"ZIP 泄漏私有用户数据：{rel}")
            continue
        for label, pattern in forbidden_patterns:
            if pattern.search(rel) or pattern.search(Path(rel).name):
                errors.append(f"ZIP 包含禁止的历史残留：{rel}（命中 {label}）")
                break

    # 2. 必需核心二进制校验
    lower_map = {k.lower(): (k, sz) for k, sz in rel_files.items()}
    required_bins = list(REQUIRED_CORE_FILES)
    if require_center:
        required_bins.append(CENTER_BINARY_NAME)
    if expect_updater:
        required_bins.append(UPDATER_BINARY_NAME)

    present_bins: list[str] = []
    for bin_name in required_bins:
        hit = lower_map.get(bin_name.lower())
        if hit is None or hit[1] <= 0:
            errors.append(f"ZIP 缺少必需二进制或文件为空：{bin_name}")
        else:
            present_bins.append(hit[0])

    for opt_bin in (CENTER_BINARY_NAME, UPDATER_BINARY_NAME):
        if opt_bin not in required_bins:
            hit = lower_map.get(opt_bin.lower())
            if hit is not None and hit[1] > 0:
                present_bins.append(hit[0])

    # 3. locales / assets 关键资源校验
    locale_files = [
        k for k in rel_files if k.lower().startswith(("assets/locales/", "locales/")) and k.lower().endswith(".json")
    ]
    if not locale_files:
        errors.append("ZIP 缺少本地化语言包（Assets/Locales/*.json）")

    font_files = [k for k in rel_files if k.lower().startswith("assets/") and Path(k).suffix.lower() in FONT_EXTENSIONS]
    if not font_files:
        errors.append("ZIP 缺少字体资源（Assets/ 下未发现字体文件）")

    return ZipVerifyResult(
        ok=len(errors) == 0,
        top_dir=top_dir,
        file_count=len(rel_files),
        errors=errors,
        present_binaries=present_bins,
    )


def extract_zip_safely(zip_path: Path, dest_dir: Path) -> Path:
    """将发布 ZIP 安全解压到空白隔离目录，并返回解压后的运行时根目录。"""
    dest_dir.mkdir(parents=True, exist_ok=True)
    dest_resolved = dest_dir.resolve()
    with zipfile.ZipFile(zip_path, "r") as zf:
        for info in zf.infolist():
            name = info.filename.replace("\\", "/")
            if name.startswith("/") or ".." in Path(name).parts:
                raise ValueError(f"拒绝解压不安全路径：{name}")
            target = (dest_resolved / name).resolve()
            if dest_resolved not in target.parents and target != dest_resolved:
                raise ValueError(f"拒绝解压目录逃逸路径：{name}")
            if info.is_dir():
                target.mkdir(parents=True, exist_ok=True)
            else:
                target.parent.mkdir(parents=True, exist_ok=True)
                with zf.open(info, "r") as src, target.open("wb") as dst:
                    dst.write(src.read())

    # 定位唯一顶层目录
    children = [p for p in dest_dir.iterdir() if p.is_dir()]
    if len(children) == 1 and (children[0] / "LyricIsland.exe").is_file():
        return children[0]
    if (dest_dir / "LyricIsland.exe").is_file():
        return dest_dir
    return children[0] if len(children) == 1 else dest_dir


def check_process_dialogs_win32(pid: int) -> list[str]:
    """在 Windows 上枚举指定 PID 的所有顶层窗口，检测是否存在 `#32770` 报错/缺失依赖弹窗。"""
    if sys.platform != "win32" or pid <= 0:
        return []

    from ctypes import wintypes

    user32 = ctypes.WinDLL("user32", use_last_error=True)
    enum_proc_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user32.EnumWindows.argtypes = [enum_proc_type, wintypes.LPARAM]
    user32.EnumWindows.restype = wintypes.BOOL
    user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user32.GetWindowThreadProcessId.restype = wintypes.DWORD
    user32.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
    user32.GetClassNameW.restype = ctypes.c_int
    user32.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
    user32.GetWindowTextW.restype = ctypes.c_int

    dialogs: list[str] = []

    def _callback(hwnd: int, _lparam: int) -> bool:
        win_pid = wintypes.DWORD(0)
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(win_pid))
        if int(win_pid.value) == pid:
            cls_buf = ctypes.create_unicode_buffer(256)
            user32.GetClassNameW(hwnd, cls_buf, len(cls_buf))
            if cls_buf.value == "#32770":
                title_buf = ctypes.create_unicode_buffer(512)
                user32.GetWindowTextW(hwnd, title_buf, len(title_buf))
                dialogs.append(f"hwnd=0x{hwnd:X}(#32770, title={title_buf.value!r})")
        return True

    user32.EnumWindows(enum_proc_type(_callback), 0)
    return dialogs


def _write_consent(data_dir: Path) -> None:
    data_dir.mkdir(parents=True, exist_ok=True)
    payload = {"accepted": True, "acceptedAtUnix": 1, "revision": CONSENT_REVISION}
    (data_dir / "consent.json").write_text(
        json.dumps(payload, ensure_ascii=False, separators=(",", ":")) + "\n",
        encoding="utf-8",
    )


def _build_isolated_smoke_env(sandbox_dir: Path, pipe_name: str) -> dict[str, str]:
    data_dir = sandbox_dir / "data"
    appdata_dir = sandbox_dir / "appdata"
    localappdata_dir = sandbox_dir / "localappdata"
    for d in (data_dir, appdata_dir, localappdata_dir):
        d.mkdir(parents=True, exist_ok=True)
    _write_consent(data_dir)
    env = dict(os.environ)
    env["LYRICISLAND_NATIVE_DATA"] = str(data_dir)
    env["LYRICISLAND_TEST_PIPE"] = pipe_name
    env["APPDATA"] = str(appdata_dir)
    env["LOCALAPPDATA"] = str(localappdata_dir)
    env["DOTISLE_CENTER_IDLE_EXIT"] = "1"
    return env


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


def parse_pe_export_names(pe_bytes: bytes) -> list[str]:
    """纯 Python 解析 PE32/PE32+ DLL 导出符号表（跨平台可用，零外部依赖）。"""
    if len(pe_bytes) < 0x40 or pe_bytes[:2] != b"MZ":
        raise ValueError("不是有效的 MZ/PE 二进制文件")
    pe_offset = struct.unpack_from("<I", pe_bytes, 0x3C)[0]
    if pe_offset + 24 > len(pe_bytes) or pe_bytes[pe_offset : pe_offset + 4] != b"PE\x00\x00":
        raise ValueError("缺少有效 PE 头部签名")

    num_sections = struct.unpack_from("<H", pe_bytes, pe_offset + 6)[0]
    opt_header_size = struct.unpack_from("<H", pe_bytes, pe_offset + 20)[0]
    opt_offset = pe_offset + 24
    if opt_offset + opt_header_size > len(pe_bytes) or opt_header_size < 2:
        raise ValueError("PE Optional Header 越界")

    magic = struct.unpack_from("<H", pe_bytes, opt_offset)[0]
    if magic == 0x10B:  # PE32
        data_dir_offset = opt_offset + 96
    elif magic == 0x20B:  # PE32+
        data_dir_offset = opt_offset + 112
    else:
        raise ValueError(f"不支持的 PE Optional Header magic=0x{magic:X}")

    if data_dir_offset + 8 > len(pe_bytes):
        raise ValueError("PE Export DataDirectory 越界")
    export_rva, export_size = struct.unpack_from("<II", pe_bytes, data_dir_offset)
    if export_rva == 0 or export_size == 0:
        return []

    sec_table_offset = opt_offset + opt_header_size
    sections: list[tuple[int, int, int, int]] = []
    for idx in range(num_sections):
        sec_off = sec_table_offset + idx * 40
        if sec_off + 40 > len(pe_bytes):
            break
        virt_size, virt_addr, raw_size, raw_ptr = struct.unpack_from("<IIII", pe_bytes, sec_off + 8)
        sections.append((virt_addr, max(virt_size, raw_size), raw_ptr, raw_size))

    def _rva_to_offset(rva: int) -> int | None:
        for virt_addr, span, raw_ptr, raw_size in sections:
            if virt_addr <= rva < virt_addr + span:
                delta = rva - virt_addr
                if delta < raw_size and raw_ptr + delta < len(pe_bytes):
                    return raw_ptr + delta
        return None

    exp_off = _rva_to_offset(export_rva)
    if exp_off is None or exp_off + 40 > len(pe_bytes):
        raise ValueError("无法将 PE Export Directory RVA 映射到文件偏移")

    num_names = struct.unpack_from("<I", pe_bytes, exp_off + 24)[0]
    names_rva = struct.unpack_from("<I", pe_bytes, exp_off + 32)[0]
    names_off = _rva_to_offset(names_rva)
    if names_off is None:
        return []

    exports: list[str] = []
    for idx in range(num_names):
        entry_off = names_off + idx * 4
        if entry_off + 4 > len(pe_bytes):
            break
        name_rva = struct.unpack_from("<I", pe_bytes, entry_off)[0]
        name_off = _rva_to_offset(name_rva)
        if name_off is None:
            continue
        end = pe_bytes.find(b"\x00", name_off)
        if end == -1:
            continue
        exports.append(pe_bytes[name_off:end].decode("ascii", errors="replace"))
    return exports


_DESKTOP_DLL_SUBPROCESS_PROBE = """
import ctypes
import json
import os
import sys
from pathlib import Path

dll_path = Path(sys.argv[1])
required_exports = json.loads(sys.argv[2])
added_dir_handle = None
lib = None
try:
    if hasattr(os, "add_dll_directory"):
        added_dir_handle = os.add_dll_directory(str(dll_path.parent))
    try:
        lib = ctypes.WinDLL(str(dll_path))
    except OSError as exc:
        print(json.dumps({"ok": False, "stage": "load", "error": str(exc)}, ensure_ascii=False))
        sys.exit(2)
    except Exception as exc:
        print(json.dumps({"ok": False, "stage": "load_exc", "error": str(exc)}, ensure_ascii=False))
        sys.exit(3)

    missing_syms = [sym for sym in required_exports if not hasattr(lib, sym)]
    if missing_syms:
        print(json.dumps({"ok": False, "stage": "exports", "missing": missing_syms}, ensure_ascii=False))
        sys.exit(4)

    abi_ver = None
    abi_fn = getattr(lib, "dotisle_desktop_abi", None)
    if callable(abi_fn):
        try:
            if hasattr(abi_fn, "restype"):
                abi_fn.restype = ctypes.c_uint32
            abi_ver = int(abi_fn())
        except Exception as exc:
            print(json.dumps({"ok": False, "stage": "abi_call", "error": str(exc)}, ensure_ascii=False))
            sys.exit(5)
        if abi_ver <= 0:
            print(json.dumps({"ok": False, "stage": "abi_value", "abi": abi_ver}, ensure_ascii=False))
            sys.exit(6)

    print(json.dumps({"ok": True, "abi": abi_ver}, ensure_ascii=False))
finally:
    if lib is not None:
        handle = getattr(lib, "_handle", None)
        if isinstance(handle, int) and not isinstance(handle, bool) and handle:
            try:
                kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
                kernel32.FreeLibrary.argtypes = [ctypes.c_void_p]
                kernel32.FreeLibrary.restype = ctypes.c_int
                kernel32.FreeLibrary(ctypes.c_void_p(handle))
            except Exception:
                pass
    if added_dir_handle is not None:
        try:
            added_dir_handle.close()
        except Exception:
            pass
""".strip()


def _free_windows_dll_handle(lib: Any) -> None:
    """在 Windows 下安全释放 ctypes DLL 的模块句柄，避免临时目录清理触发 WinError 5。"""
    if sys.platform != "win32":
        return
    handle = getattr(lib, "_handle", None)
    if isinstance(handle, int) and not isinstance(handle, bool) and handle:
        try:
            kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
            kernel32.FreeLibrary.argtypes = [ctypes.c_void_p]
            kernel32.FreeLibrary.restype = ctypes.c_int
            kernel32.FreeLibrary(ctypes.c_void_p(handle))
        except Exception:
            pass


def _parse_probe_json(stdout: str) -> dict[str, Any] | None:
    lines = [line.strip() for line in (stdout or "").splitlines() if line.strip()]
    for line in reversed(lines):
        try:
            parsed = json.loads(line)
        except json.JSONDecodeError:
            continue
        if isinstance(parsed, dict):
            return parsed
    return None


def _verify_desktop_dll_via_subprocess(
    dll_path: Path,
    required_exports: Sequence[str],
    *,
    subprocess_runner: Callable[..., subprocess.CompletedProcess[str]] | None = None,
    timeout_s: float = 30.0,
) -> tuple[bool, str]:
    runner = subprocess_runner if subprocess_runner is not None else subprocess.run
    cmd = [
        sys.executable,
        "-c",
        _DESKTOP_DLL_SUBPROCESS_PROBE,
        str(dll_path),
        json.dumps(list(required_exports), ensure_ascii=False),
    ]
    run_kwargs: dict[str, Any] = {
        "capture_output": True,
        "text": True,
        "timeout": timeout_s,
        "check": False,
    }
    if sys.platform == "win32":
        run_kwargs["creationflags"] = getattr(subprocess, "CREATE_NO_WINDOW", 0x08000000)

    try:
        proc = runner(cmd, **run_kwargs)
    except subprocess.TimeoutExpired:
        return False, f"ctypes.WinDLL 子进程校验 {DESKTOP_DLL_NAME} 超时（>{timeout_s:.1f}s）"
    except OSError as exc:
        return False, f"启动 {DESKTOP_DLL_NAME} WinDLL 校验子进程失败：{exc}"

    payload = _parse_probe_json(proc.stdout or "")
    if proc.returncode != 0:
        if payload is not None:
            stage = payload.get("stage")
            if stage == "load":
                return (
                    False,
                    f"ctypes.WinDLL 加载 {DESKTOP_DLL_NAME} 失败（可能缺失依赖 DLL）：{payload.get('error', '')}",
                )
            if stage == "load_exc":
                return False, f"加载 {DESKTOP_DLL_NAME} 异常：{payload.get('error', '')}"
            if stage == "exports":
                missing = payload.get("missing") or []
                return False, f"{DESKTOP_DLL_NAME} 运行期缺少必需 ABI 导出符号：{', '.join(str(s) for s in missing)}"
            if stage == "abi_call":
                return False, f"调用 {DESKTOP_DLL_NAME} dotisle_desktop_abi() 失败：{payload.get('error', '')}"
            if stage == "abi_value":
                return False, f"{DESKTOP_DLL_NAME} dotisle_desktop_abi() 返回非法版本号：{payload.get('abi')}"
        err_text = (proc.stderr or proc.stdout or "").strip()
        suffix = f"：{err_text}" if err_text else ""
        return False, f"ctypes.WinDLL 子进程校验 {DESKTOP_DLL_NAME} 失败（exit={proc.returncode}）{suffix}"

    if payload is None or payload.get("ok") is not True:
        return False, f"ctypes.WinDLL 子进程校验 {DESKTOP_DLL_NAME} 输出格式非法：{(proc.stdout or '').strip()!r}"

    abi_note = ""
    abi_ver = payload.get("abi")
    if abi_ver is not None:
        if not isinstance(abi_ver, int) or isinstance(abi_ver, bool) or abi_ver <= 0:
            return False, f"{DESKTOP_DLL_NAME} dotisle_desktop_abi() 返回非法版本号：{abi_ver}"
        abi_note = f", abi={abi_ver}"
    elif "dotisle_desktop_abi" in required_exports:
        return False, f"{DESKTOP_DLL_NAME} 子进程未返回有效 dotisle_desktop_abi() 版本号"

    return (
        True,
        f"{DESKTOP_DLL_NAME} WinDLL 加载与 {len(required_exports)} 项 C ABI 导出校验通过{abi_note}",
    )


def verify_desktop_dll_abi(
    dll_path: Path,
    *,
    required_exports: Sequence[str] = REQUIRED_DESKTOP_DLL_EXPORTS,
    dll_loader: DllLoader | None = None,
    is_windows: bool | None = None,
    subprocess_runner: Callable[..., subprocess.CompletedProcess[str]] | None = None,
    timeout_s: float = 30.0,
) -> tuple[bool, str]:
    """校验 dotisle_desktop.dll 的 C ABI 导出符号完整性及 Windows WinDLL 加载依赖无缺失。"""
    if not dll_path.is_file():
        return False, f"缺少 {DESKTOP_DLL_NAME}：{dll_path}"
    try:
        raw_bytes = dll_path.read_bytes()
    except OSError as exc:
        return False, f"无法读取 {DESKTOP_DLL_NAME}：{exc}"
    if not raw_bytes:
        return False, f"{DESKTOP_DLL_NAME} 为空文件：{dll_path}"

    win = (sys.platform == "win32") if is_windows is None else is_windows
    pe_exports: list[str] | None = None
    pe_parse_err = ""
    if len(raw_bytes) >= 0x40 and raw_bytes[:2] == b"MZ":
        try:
            pe_exports = parse_pe_export_names(raw_bytes)
        except ValueError as exc:
            pe_parse_err = str(exc)
    else:
        pe_parse_err = "文件头缺少 MZ 魔数"

    if pe_exports is not None:
        missing_pe = [sym for sym in required_exports if sym not in pe_exports]
        if missing_pe:
            return False, f"{DESKTOP_DLL_NAME} PE 导出表缺少必需 C ABI 符号：{', '.join(missing_pe)}"

    # 在 Windows 默认路径下通过短生命周期子进程执行 WinDLL 加载与 ABI 校验，
    # 退出后由 OS 100% 释放 DLL 映射句柄，彻底杜绝临时目录清理触发 WinError 5。
    if win and dll_loader is None:
        return _verify_desktop_dll_via_subprocess(
            dll_path,
            required_exports,
            subprocess_runner=subprocess_runner,
            timeout_s=timeout_s,
        )

    # 外部单测注入自定义 dll_loader 时保持原注入接口兼容，并在 Windows 下安全释放 _handle
    if dll_loader is not None:
        lib: Any = None
        try:
            try:
                lib = dll_loader(str(dll_path))
            except OSError as exc:
                return False, f"ctypes.WinDLL 加载 {DESKTOP_DLL_NAME} 失败（可能缺失依赖 DLL）：{exc}"
            except Exception as exc:
                return False, f"加载 {DESKTOP_DLL_NAME} 异常：{exc}"

            missing_syms = [sym for sym in required_exports if not hasattr(lib, sym)]
            if missing_syms:
                return False, f"{DESKTOP_DLL_NAME} 运行期缺少必需 ABI 导出符号：{', '.join(missing_syms)}"

            abi_note = ""
            abi_fn = getattr(lib, "dotisle_desktop_abi", None)
            if callable(abi_fn):
                try:
                    if hasattr(abi_fn, "restype"):
                        abi_fn.restype = ctypes.c_uint32
                    abi_ver = int(abi_fn())
                    if abi_ver <= 0:
                        return False, f"{DESKTOP_DLL_NAME} dotisle_desktop_abi() 返回非法版本号：{abi_ver}"
                    abi_note = f", abi={abi_ver}"
                except Exception as exc:
                    return False, f"调用 {DESKTOP_DLL_NAME} dotisle_desktop_abi() 失败：{exc}"
            return (
                True,
                f"{DESKTOP_DLL_NAME} WinDLL 加载与 {len(required_exports)} 项 C ABI 导出校验通过{abi_note}",
            )
        finally:
            if lib is not None:
                _free_windows_dll_handle(lib)

    if pe_exports is None:
        return False, f"{DESKTOP_DLL_NAME} PE 导出表校验失败：{pe_parse_err}"
    return (
        True,
        f"{DESKTOP_DLL_NAME} PE 导出表 {len(required_exports)} 项 C ABI 符号全部齐全",
    )


def run_post_package_smoke_suite(
    *,
    artifact_dir: Path,
    work_dir: Path,
    pipe_prefix: str,
    version: str = DEFAULT_VERSION,
    require_center: bool = False,
    expect_center_gui: bool = False,
    run_live_launch: bool = True,
    pipe_timeout_s: float = 8.0,
    shutdown_timeout_s: float = 6.0,
    hold_s: float = 1.5,
    launcher: ProcessLauncher = _default_launcher,
    pipe_requester: PipeRequester | None = None,
    dialog_checker: DialogChecker = check_process_dialogs_win32,
    dll_loader: DllLoader | None = None,
    is_windows: bool | None = None,
    sleep_fn: Callable[[float], None] = time.sleep,
    forbidden_patterns: Sequence[tuple[str, re.Pattern[str]]] = DEFAULT_FORBIDDEN_ZIP_PATTERNS,
) -> list[PostPackageOutcome]:
    """执行最终发布包打包校验 + 空白隔离目录解压即跑真机冒烟闭环。"""
    outcomes: list[PostPackageOutcome] = []
    category = "发布包解压即跑冒烟"

    # 1. 打包并校验发布结构 ZIP
    t0 = time.monotonic()
    pkg_dir = work_dir / "post_package_smoke"
    zip_path = pkg_dir / f"LyricIsland-{version}-Portable.zip"
    expect_updater = (artifact_dir / UPDATER_BINARY_NAME).is_file()
    try:
        _, packed_count = package_release_zip(artifact_dir, zip_path, version=version)
        verify_res = verify_release_zip(
            zip_path,
            require_center=require_center,
            expect_updater=expect_updater,
            forbidden_patterns=forbidden_patterns,
        )
    except Exception as exc:
        outcomes.append(
            PostPackageOutcome(
                case_id="post-package-zip-integrity",
                category=category,
                passed=False,
                duration_s=time.monotonic() - t0,
                detail=f"打包或校验发布 ZIP 异常：{exc}",
            )
        )
        return outcomes

    if not verify_res.ok:
        outcomes.append(
            PostPackageOutcome(
                case_id="post-package-zip-integrity",
                category=category,
                passed=False,
                duration_s=time.monotonic() - t0,
                detail="发布 ZIP 校验失败：" + "; ".join(verify_res.errors[:6]),
            )
        )
        return outcomes

    outcomes.append(
        PostPackageOutcome(
            case_id="post-package-zip-integrity",
            category=category,
            passed=True,
            duration_s=time.monotonic() - t0,
            detail=(
                f"发布 ZIP 打包与完整性校验通过：{zip_path.name}（顶层目录={verify_res.top_dir}/, "
                f"文件数={packed_count}, 关键二进制=[{', '.join(verify_res.present_binaries)}], 零历史残留）"
            ),
        )
    )

    win = (sys.platform == "win32") if is_windows is None else is_windows
    if not run_live_launch or pipe_requester is None:
        if win or dll_loader is not None:
            t_abi = time.monotonic()
            abi_ok, abi_detail = verify_desktop_dll_abi(
                artifact_dir / DESKTOP_DLL_NAME,
                dll_loader=dll_loader,
                is_windows=win,
            )
            outcomes.append(
                PostPackageOutcome(
                    case_id="post-package-desktop-dll-abi",
                    category=category,
                    passed=abi_ok,
                    duration_s=time.monotonic() - t_abi,
                    detail=abi_detail,
                )
            )
        return outcomes

    # 2. 解压到全新空白隔离临时目录并从解压目录实机启动双进程 + Named Pipe 握手
    t1 = time.monotonic()
    island_proc: ManagedProcess | None = None
    center_proc: ManagedProcess | None = None
    with tempfile.TemporaryDirectory(prefix="dotisle-clean-extract-") as extract_tmp:
        extract_root = Path(extract_tmp) / "unpacked"
        sandbox_dir = Path(extract_tmp) / "sandbox"
        try:
            runtime_root = extract_zip_safely(zip_path, extract_root)

            # 2a. 解压目录内 dotisle_desktop.dll ABI 与依赖完整性校验
            if win or dll_loader is not None:
                t_abi = time.monotonic()
                abi_ok, abi_detail = verify_desktop_dll_abi(
                    runtime_root / DESKTOP_DLL_NAME,
                    dll_loader=dll_loader,
                    is_windows=win,
                )
                outcomes.append(
                    PostPackageOutcome(
                        case_id="post-package-desktop-dll-abi",
                        category=category,
                        passed=abi_ok,
                        duration_s=time.monotonic() - t_abi,
                        detail=abi_detail,
                    )
                )
                if not abi_ok:
                    return outcomes

            extracted_island = runtime_root / "LyricIsland.exe"
            extracted_center = runtime_root / CENTER_BINARY_NAME
            if not extracted_island.is_file():
                raise RuntimeError(f"解压目录缺少 LyricIsland.exe：{runtime_root}")

            pipe_name = f"{pipe_prefix}.PostPkg.{os.getpid()}"
            pipe_path = f"\\\\.\\pipe\\{pipe_name}"
            env = _build_isolated_smoke_env(sandbox_dir, pipe_name)

            island_proc = launcher([str(extracted_island), "--startup"], env, runtime_root)
            if island_proc.poll() is not None:
                raise RuntimeError(f"解压目录启动 LyricIsland.exe 立即退出（exit={island_proc.poll()}）")

            state_resp = pipe_requester(pipe_path, "state", None, pipe_timeout_s)
            if not isinstance(state_resp, dict) or state_resp.get("success") is not True:
                raise RuntimeError(f"解压目录 LyricIsland.exe Named Pipe 握手失败：{state_resp}")

            island_dialogs = dialog_checker(island_proc.pid)
            if island_dialogs:
                raise RuntimeError(f"解压目录 LyricIsland.exe 检测到意外 #32770 弹窗：{', '.join(island_dialogs)}")

            center_checked = False
            center_rc: int | None = None
            if extracted_center.is_file():
                center_checked = True
                center_proc = launcher([str(extracted_center), "--page=general"], env, runtime_root)
                sleep_fn(max(0.0, hold_s))

                if island_proc.poll() is not None:
                    raise RuntimeError(f"解压目录双进程共存期间 LyricIsland.exe 提前退出（exit={island_proc.poll()}）")
                center_early_rc = center_proc.poll()
                if center_early_rc is not None and (expect_center_gui or center_early_rc != 0):
                    raise RuntimeError(f"解压目录 LyricIsland.Center.exe 异常退出（exit={center_early_rc}）")

                center_dialogs = dialog_checker(center_proc.pid)
                if center_dialogs:
                    raise RuntimeError(
                        f"解压目录 LyricIsland.Center.exe 检测到意外 #32770 弹窗：{', '.join(center_dialogs)}"
                    )
            elif require_center:
                raise RuntimeError(f"已开启 --require-center 但解压目录缺少 {CENTER_BINARY_NAME}")

            # 双向配置同步验证
            upd_resp = pipe_requester(pipe_path, "update", {"key": "SettingsTheme", "value": "Dark"}, pipe_timeout_s)
            if not isinstance(upd_resp, dict) or upd_resp.get("success") is not True:
                raise RuntimeError(f"解压目录 Named Pipe update 同步失败：{upd_resp}")
            verify_resp = pipe_requester(pipe_path, "state", None, pipe_timeout_s)
            synced_theme = (
                (verify_resp.get("settings") or {}).get("SettingsTheme") if isinstance(verify_resp, dict) else None
            )
            if synced_theme != "Dark":
                raise RuntimeError(f"解压目录 Named Pipe 回读不一致：expected='Dark', actual={synced_theme!r}")

            # 再次复核零 #32770 弹窗
            post_island_dialogs = dialog_checker(island_proc.pid)
            if post_island_dialogs:
                raise RuntimeError(f"运行后 LyricIsland.exe 检测到 #32770 弹窗：{', '.join(post_island_dialogs)}")

            stop_ok_center = True
            note_center = "未启用"
            if center_proc is not None:
                stop_ok_center, center_rc, note_center = _stop_process_tree(center_proc, timeout_s=shutdown_timeout_s)
            stop_ok_island, island_rc, note_island = _stop_process_tree(island_proc, timeout_s=shutdown_timeout_s)
            if not (stop_ok_center and stop_ok_island):
                raise RuntimeError(f"优雅退出异常：center=({note_center}), island=({note_island})")
            if island_proc.poll() is None or (center_proc is not None and center_proc.poll() is None):
                raise RuntimeError("退出后仍存在残留进程")

            outcomes.append(
                PostPackageOutcome(
                    case_id="post-package-clean-extract-smoke",
                    category=category,
                    passed=True,
                    duration_s=time.monotonic() - t1,
                    detail=(
                        f"空白隔离目录解压即跑通过：双进程存活（center={center_checked}, center_rc={center_rc}, "
                        f"island_rc={island_rc}）、零 #32770 缺失依赖弹窗、Named Pipe `{pipe_path}` 双向握手与状态同步成功、"
                        f"优雅退出零残留"
                    ),
                )
            )
        except Exception as exc:
            outcomes.append(
                PostPackageOutcome(
                    case_id="post-package-clean-extract-smoke",
                    category=category,
                    passed=False,
                    duration_s=time.monotonic() - t1,
                    detail=f"空白隔离目录解压即跑失败：{exc}",
                )
            )
        finally:
            for proc in (center_proc, island_proc):
                if proc is not None and proc.poll() is None:
                    _stop_process_tree(proc, timeout_s=shutdown_timeout_s)

    return outcomes
