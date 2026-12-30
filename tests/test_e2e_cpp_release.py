#!/usr/bin/env python3
"""build/e2e_cpp_release.py 发布验收门禁（fail-closed）跨平台单元测试。"""

from __future__ import annotations

import hashlib
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
import urllib.error
import zipfile
from email.message import Message
from pathlib import Path
from unittest.mock import MagicMock, patch

REPO_ROOT = Path(__file__).resolve().parent.parent
BUILD_DIR = REPO_ROOT / "build"
TOOLS_DIR = REPO_ROOT / "tools"
for _dir in (BUILD_DIR, TOOLS_DIR):
    if str(_dir) not in sys.path:
        sys.path.insert(0, str(_dir))

import e2e_cpp_release
from verification_contract import resolve_source_version


def create_valid_runtime_tree(root: Path, version: str) -> None:
    """构造满足 DotIsle 完整性契约的最小模拟运行时目录，并生成 RuntimeFiles.json。"""
    root.mkdir(parents=True, exist_ok=True)
    for binary in sorted(e2e_cpp_release.REQUIRED_BINARIES):
        (root / binary).write_bytes(b"MZ-stub-" + binary.encode("ascii"))

    runtime_files = [
        "Portable.json",
        "LICENSE",
        "THIRD-PARTY-NOTICES.md",
        "Assets/UpdateSources.json",
        "Assets/DotIsle-Tray.ico",
        "Assets/DemoCover.png",
        "Assets/Fonts/NotoSansSC.ttf",
        "Assets/Fonts/NotoSansJP.ttf",
        "Assets/MaterialSymbols/play_arrow.svg",
        "Assets/MaterialSymbols/pause.svg",
        "Assets/MaterialSymbols/skip_previous.svg",
        "Assets/MaterialSymbols/skip_next.svg",
        "Assets/Sounds/notify.wav",
        "Assets/TransportIcons/default.png",
        "Assets/DeviceIcons/headphones.png",
        "licenses/MIT.txt",
    ]
    for rel in runtime_files:
        target = root / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(b"fixture-" + rel.encode("utf-8"))

    e2e_cpp_release.generate_runtime_inventory(root, version)


def write_sha256_manifests(assets_dir: Path, version: str) -> None:
    """按发布工作流约定生成 DotIsle 与 LyricIsland 两套 SHA-256 校验清单。"""
    dot_lines: list[str] = []
    for p in sorted(assets_dir.iterdir(), key=lambda x: x.name):
        if p.is_file() and not p.name.endswith("-SHA256.txt"):
            dot_lines.append(f"{e2e_cpp_release.sha256_file(p).lower()}  {p.name}")
    (assets_dir / f"DotIsle-{version}-SHA256.txt").write_text("\n".join(dot_lines) + "\n", encoding="utf-8")

    compat_zip = assets_dir / f"LyricIsland-{version}-Portable.zip"
    if compat_zip.is_file():
        compat_hash = e2e_cpp_release.sha256_file(compat_zip).lower()
        (assets_dir / f"LyricIsland-{version}-SHA256.txt").write_text(
            f"{compat_hash}  {compat_zip.name}\n",
            encoding="utf-8",
        )


def create_real_7z_archive(source_dir: Path, archive_path: Path) -> None:
    """使用系统 7z 工具打包真实 .7z 归档（以 source_dir 目录名为唯一顶层目录）。"""
    seven_zip = e2e_cpp_release.find_7z_executable()
    if seven_zip is None:
        raise RuntimeError("测试环境缺少 7z 可执行工具，无法构造真实 .7z 归档夹具")
    if archive_path.exists():
        archive_path.unlink()
    proc = subprocess.run(
        [seven_zip, "a", "-t7z", str(archive_path), source_dir.name],
        cwd=source_dir.parent,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        check=False,
    )
    if proc.returncode != 0:
        raise RuntimeError(f"打包 7z 夹具失败: {proc.stderr or proc.stdout}")


def create_complete_release_assets(
    assets_dir: Path,
    version: str,
    *,
    drop_runtime_rel: str | None = None,
    add_forbidden_binary: str | None = None,
    add_extra_binary: str | None = None,
    corrupt_inventory_hash: bool = False,
) -> None:
    """构造完整有效的发布产物目录（含 Portable.zip、真实 Portable.7z、Source.zip、Setup.exe 及双套 SHA-256 清单）。"""
    assets_dir.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="dotisle-stage-") as stage_tmp:
        stage_root = Path(stage_tmp) / f"LyricIsland-{version}"
        create_valid_runtime_tree(stage_root, version)

        if drop_runtime_rel is not None:
            victim = stage_root / drop_runtime_rel
            if victim.is_file():
                victim.unlink()
            e2e_cpp_release.generate_runtime_inventory(stage_root, version)

        if add_forbidden_binary is not None:
            (stage_root / add_forbidden_binary).write_bytes(b"MZ-forbidden")
            e2e_cpp_release.generate_runtime_inventory(stage_root, version)

        if add_extra_binary is not None:
            (stage_root / add_extra_binary).write_bytes(b"MZ-rogue-extra")
            e2e_cpp_release.generate_runtime_inventory(stage_root, version)

        compat_zip = assets_dir / f"LyricIsland-{version}-Portable.zip"
        if corrupt_inventory_hash:
            inv_path = stage_root / "Assets" / "RuntimeFiles.json"
            inv = json.loads(inv_path.read_text(encoding="utf-8"))
            inv["files"]["LyricIsland.exe"] = "0" * 64
            inv_path.write_text(json.dumps(inv, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

        with zipfile.ZipFile(compat_zip, "w", compression=zipfile.ZIP_DEFLATED) as zf:
            for p in sorted(stage_root.rglob("*")):
                if p.is_file():
                    zf.write(p, f"LyricIsland-{version}/{p.relative_to(stage_root).as_posix()}")

        # 真实 7z 主便携包（以 DotIsle-{version} 为唯一顶层目录）
        dotisle_stage = Path(stage_tmp) / f"DotIsle-{version}"
        shutil.copytree(stage_root, dotisle_stage)
        create_real_7z_archive(dotisle_stage, assets_dir / f"DotIsle-{version}-Portable.7z")

    # 源码 ZIP 归档
    source_zip = assets_dir / f"DotIsle-{version}-Source.zip"
    with zipfile.ZipFile(source_zip, "w", compression=zipfile.ZIP_DEFLATED) as szf:
        szf.writestr(f"DotIsle-{version}-Source/CMakeLists.txt", f"project(island_core VERSION {version})\n")

    # 安装器可执行产物（PE MZ 头 + 非空载荷）
    (assets_dir / f"DotIsle-{version}-Setup.exe").write_bytes(b"MZ\x90\x00dotisle-setup-stub")

    # 发布说明与双套 SHA-256 清单
    (assets_dir / f"DotIsle-{version}-Notes.md").write_text(f"# DotIsle v{version}\n", encoding="utf-8")
    write_sha256_manifests(assets_dir, version)


class E2eCppReleaseAssetsGateTests(unittest.TestCase):
    def test_public_mirror_checks_all_dotisle_and_compat_assets(self) -> None:
        version = "6.0.0"
        all_assets = {
            f"DotIsle-{version}-SHA256.txt": b"dot-sha",
            f"DotIsle-{version}-Portable.7z": b"dot-7z",
            f"DotIsle-{version}-Setup.exe": b"dot-setup",
            f"LyricIsland-{version}-SHA256.txt": b"compat-sha",
            f"LyricIsland-{version}-Portable.zip": b"compat-zip",
        }
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for name, payload in all_assets.items():
                (root / name).write_bytes(payload)

            cases = [
                # 仅含旧版 LyricIsland-* 兼容包、缺少 DotIsle-* 主产物必须失败
                (
                    {
                        f"LyricIsland-{version}-SHA256.txt": b"compat-sha",
                        f"LyricIsland-{version}-Portable.zip": b"compat-zip",
                    },
                    False,
                ),
                # 某个主产物哈希篡改必须失败
                ({**all_assets, f"DotIsle-{version}-Portable.7z": b"tampered"}, False),
                # 全部 5 个主产物与兼容包完整匹配必须通过
                (dict(all_assets), True),
            ]
            for remote, expected_ok in cases:
                with self.subTest(expected_ok=expected_ok, keys=sorted(remote)):
                    metadata = {
                        "assets": [
                            {"name": name, "browser_download_url": f"https://example.test/{name}"}
                            for name in remote
                        ]
                    }

                    def open_asset(request, *, timeout):
                        if request.full_url.startswith("https://api.github.com/"):
                            return io.BytesIO(json.dumps(metadata).encode())
                        return io.BytesIO(remote[request.full_url.rsplit("/", 1)[1]])

                    with patch.object(e2e_cpp_release.urllib.request, "urlopen", side_effect=open_asset):
                        result = e2e_cpp_release.check_public_mirrors(
                            root,
                            root,
                            version,
                            ["github"],
                            sleep_fn=lambda _s: None,
                        )
                    self.assertEqual(result["ok"], expected_ok, msg=str(result))

    VERSION = resolve_source_version(REPO_ROOT)

    def test_non_object_inventory_fails_even_with_correct_archive_hashes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            assets = Path(tmp)
            create_complete_release_assets(assets, self.VERSION)
            archive = assets / f"LyricIsland-{self.VERSION}-Portable.zip"
            with zipfile.ZipFile(archive) as zf:
                entries = {name: zf.read(name) for name in zf.namelist()}
            for invalid in (b"null", b"[]", b"false"):
                with self.subTest(invalid=invalid):
                    with zipfile.ZipFile(archive, "w") as zf:
                        for name, data in entries.items():
                            zf.writestr(name, invalid if name.endswith("/RuntimeFiles.json") else data)
                    write_sha256_manifests(assets, self.VERSION)
                    result = e2e_cpp_release.check_assets_gate(assets, self.VERSION)
                    self.assertFalse(result["ok"])
                    self.assertTrue(any("RuntimeFiles.json" in msg for msg in result["errors"]))

    def test_ambiguous_manifest_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            assets = Path(tmp)
            create_complete_release_assets(assets, self.VERSION)
            manifest = assets / f"DotIsle-{self.VERSION}-SHA256.txt"
            text = manifest.read_text(encoding="utf-8")
            manifest.write_text(text + text, encoding="utf-8")
            self.assertFalse(e2e_cpp_release.check_assets_gate(assets, self.VERSION)["ok"])

    def test_complete_valid_assets_passes_gate_and_cli(self) -> None:
        with tempfile.TemporaryDirectory(prefix="e2e-assets-ok-") as tmp:
            assets_dir = Path(tmp) / "public-release"
            create_complete_release_assets(assets_dir, self.VERSION)

            res = e2e_cpp_release.check_assets_gate(assets_dir, self.VERSION)
            self.assertTrue(res["ok"], msg=str(res))
            self.assertEqual(res["errors"], [])
            self.assertGreaterEqual(res["manifests"][f"DotIsle-{self.VERSION}-SHA256.txt"], 4)
            self.assertEqual(res["manifests"][f"LyricIsland-{self.VERSION}-SHA256.txt"], 1)

            report_path = Path(tmp) / "report.json"
            proc = subprocess.run(
                [
                    sys.executable,
                    str(BUILD_DIR / "e2e_cpp_release.py"),
                    "--repo",
                    str(REPO_ROOT),
                    "--version",
                    self.VERSION,
                    "--assets",
                    str(assets_dir),
                    "--report",
                    str(report_path),
                ],
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                check=False,
            )
            self.assertEqual(proc.returncode, 0, msg=f"stdout={proc.stdout}\nstderr={proc.stderr}")
            saved = json.loads(report_path.read_text(encoding="utf-8"))
            self.assertTrue(saved["ok"])
            self.assertTrue(saved["gates"]["assets"]["ok"])

    def test_empty_or_missing_assets_directory_fails_closed(self) -> None:
        with tempfile.TemporaryDirectory(prefix="e2e-assets-empty-") as tmp:
            missing_dir = Path(tmp) / "does-not-exist"
            res_missing = e2e_cpp_release.check_assets_gate(missing_dir, self.VERSION)
            self.assertFalse(res_missing["ok"])
            self.assertTrue(any("发布目录不存在" in e for e in res_missing["errors"]))

            empty_dir = Path(tmp) / "empty-release"
            empty_dir.mkdir()
            res_empty = e2e_cpp_release.check_assets_gate(empty_dir, self.VERSION)
            self.assertFalse(res_empty["ok"])
            self.assertTrue(any("SHA-256" in e for e in res_empty["errors"]))
            self.assertTrue(any("Portable.zip" in e for e in res_empty["errors"]))
            self.assertTrue(any("Portable.7z" in e for e in res_empty["errors"]))
            self.assertTrue(any("Source.zip" in e for e in res_empty["errors"]))
            self.assertTrue(any("Setup.exe" in e for e in res_empty["errors"]))

    def test_missing_any_required_release_artifact_fails_closed(self) -> None:
        required_artifacts = [
            f"DotIsle-{self.VERSION}-SHA256.txt",
            f"LyricIsland-{self.VERSION}-SHA256.txt",
            f"LyricIsland-{self.VERSION}-Portable.zip",
            f"DotIsle-{self.VERSION}-Portable.7z",
            f"DotIsle-{self.VERSION}-Source.zip",
            f"DotIsle-{self.VERSION}-Setup.exe",
        ]
        for victim_name in required_artifacts:
            with self.subTest(missing_artifact=victim_name), tempfile.TemporaryDirectory(prefix="e2e-miss-") as tmp:
                assets_dir = Path(tmp) / "public-release"
                create_complete_release_assets(assets_dir, self.VERSION)
                (assets_dir / victim_name).unlink()

                res = e2e_cpp_release.check_assets_gate(assets_dir, self.VERSION)
                self.assertFalse(res["ok"], msg=f"缺失 {victim_name} 时必须 fail-closed")
                self.assertTrue(any(victim_name in e for e in res["errors"]), msg=str(res["errors"]))

                proc = subprocess.run(
                    [
                        sys.executable,
                        str(BUILD_DIR / "e2e_cpp_release.py"),
                        "--repo",
                        str(REPO_ROOT),
                        "--version",
                        self.VERSION,
                        "--assets",
                        str(assets_dir),
                    ],
                    capture_output=True,
                    text=True,
                    encoding="utf-8",
                    errors="replace",
                    check=False,
                )
                self.assertNotEqual(proc.returncode, 0, msg=f"CLI 缺失 {victim_name} 时必须返回非零退出码")

    def test_manifest_tampering_malformed_or_incomplete_fails_closed(self) -> None:
        # 1. 哈希篡改
        with tempfile.TemporaryDirectory(prefix="e2e-hash-bad-") as tmp:
            assets_dir = Path(tmp) / "public-release"
            create_complete_release_assets(assets_dir, self.VERSION)
            (assets_dir / f"DotIsle-{self.VERSION}-Setup.exe").write_bytes(b"MZ-tampered-installer")
            res = e2e_cpp_release.check_assets_gate(assets_dir, self.VERSION)
            self.assertFalse(res["ok"])
            self.assertTrue(any("哈希不匹配" in e for e in res["errors"]), msg=str(res["errors"]))

        # 2. 清单格式损坏
        with tempfile.TemporaryDirectory(prefix="e2e-mf-bad-") as tmp:
            assets_dir = Path(tmp) / "public-release"
            create_complete_release_assets(assets_dir, self.VERSION)
            (assets_dir / f"LyricIsland-{self.VERSION}-SHA256.txt").write_text("not-a-valid-sha256-line\n", encoding="utf-8")
            res = e2e_cpp_release.check_assets_gate(assets_dir, self.VERSION)
            self.assertFalse(res["ok"])
            self.assertTrue(any("非法校验行" in e or "不含任何有效" in e for e in res["errors"]), msg=str(res["errors"]))

        # 3. 主清单漏列核心产物（如漏列 Source.zip）
        with tempfile.TemporaryDirectory(prefix="e2e-mf-omit-") as tmp:
            assets_dir = Path(tmp) / "public-release"
            create_complete_release_assets(assets_dir, self.VERSION)
            dot_mf = assets_dir / f"DotIsle-{self.VERSION}-SHA256.txt"
            kept = [ln for ln in dot_mf.read_text(encoding="utf-8").splitlines() if "Source.zip" not in ln]
            dot_mf.write_text("\n".join(kept) + "\n", encoding="utf-8")
            res = e2e_cpp_release.check_assets_gate(assets_dir, self.VERSION)
            self.assertFalse(res["ok"])
            self.assertTrue(any("缺少必需发布产物校验项" in e and "Source.zip" in e for e in res["errors"]), msg=str(res["errors"]))

    def test_corrupted_archives_and_missing_critical_zip_contents_fail_closed(self) -> None:
        # 1. 损坏 Portable.zip
        with tempfile.TemporaryDirectory(prefix="e2e-zip-bad-") as tmp:
            assets_dir = Path(tmp) / "public-release"
            create_complete_release_assets(assets_dir, self.VERSION)
            (assets_dir / f"LyricIsland-{self.VERSION}-Portable.zip").write_bytes(b"not-a-zip")
            write_sha256_manifests(assets_dir, self.VERSION)
            res = e2e_cpp_release.check_assets_gate(assets_dir, self.VERSION)
            self.assertFalse(res["ok"])
            self.assertTrue(any("损坏" in e for e in res["errors"]), msg=str(res["errors"]))

        # 2. 损坏 7z 魔数头
        with tempfile.TemporaryDirectory(prefix="e2e-7z-bad-") as tmp:
            assets_dir = Path(tmp) / "public-release"
            create_complete_release_assets(assets_dir, self.VERSION)
            (assets_dir / f"DotIsle-{self.VERSION}-Portable.7z").write_bytes(b"bad-7z-header")
            write_sha256_manifests(assets_dir, self.VERSION)
            res = e2e_cpp_release.check_assets_gate(assets_dir, self.VERSION)
            self.assertFalse(res["ok"])
            self.assertTrue(any("7z" in e for e in res["errors"]), msg=str(res["errors"]))

        # 3. Portable.zip 缺少关键可执行文件（LyricIsland.exe）
        with tempfile.TemporaryDirectory(prefix="e2e-exe-miss-") as tmp:
            assets_dir = Path(tmp) / "public-release"
            create_complete_release_assets(assets_dir, self.VERSION, drop_runtime_rel="LyricIsland.exe")
            res = e2e_cpp_release.check_assets_gate(assets_dir, self.VERSION)
            self.assertFalse(res["ok"])
            self.assertTrue(any("LyricIsland.exe" in e for e in res["errors"]), msg=str(res["errors"]))

        # 4. Portable.zip 缺少多语言字体文件（NotoSansSC.ttf）
        with tempfile.TemporaryDirectory(prefix="e2e-font-miss-") as tmp:
            assets_dir = Path(tmp) / "public-release"
            create_complete_release_assets(assets_dir, self.VERSION, drop_runtime_rel="Assets/Fonts/NotoSansSC.ttf")
            res = e2e_cpp_release.check_assets_gate(assets_dir, self.VERSION)
            self.assertFalse(res["ok"])
            self.assertTrue(any("NotoSansSC.ttf" in e for e in res["errors"]), msg=str(res["errors"]))

        # 5. Portable.zip 混入禁止文件
        with tempfile.TemporaryDirectory(prefix="e2e-forbid-") as tmp:
            assets_dir = Path(tmp) / "public-release"
            create_complete_release_assets(assets_dir, self.VERSION, add_forbidden_binary="island_poc.exe")
            res = e2e_cpp_release.check_assets_gate(assets_dir, self.VERSION)
            self.assertFalse(res["ok"])
            self.assertTrue(any("禁止文件" in e for e in res["errors"]), msg=str(res["errors"]))

        # 6. Portable.zip 内 RuntimeFiles.json 哈希不匹配
        with tempfile.TemporaryDirectory(prefix="e2e-inv-bad-") as tmp:
            assets_dir = Path(tmp) / "public-release"
            create_complete_release_assets(assets_dir, self.VERSION, corrupt_inventory_hash=True)
            res = e2e_cpp_release.check_assets_gate(assets_dir, self.VERSION)
            self.assertFalse(res["ok"])
            self.assertTrue(any("RuntimeFiles.json" in e and "哈希" in e for e in res["errors"]), msg=str(res["errors"]))

    def test_7z_missing_tool_and_corrupted_contents_fail_closed(self) -> None:
        # 1. 缺少 7z 可执行文件时必须 fail-closed
        with tempfile.TemporaryDirectory(prefix="e2e-no-7z-") as tmp:
            assets_dir = Path(tmp) / "public-release"
            create_complete_release_assets(assets_dir, self.VERSION)
            with (
                patch.object(e2e_cpp_release, "_find_sevenzip_exe", return_value=None),
                patch.dict(sys.modules, {"py7zr": None}),
            ):
                res = e2e_cpp_release.check_assets_gate(assets_dir, self.VERSION)
            self.assertFalse(res["ok"])
            self.assertTrue(any("7z" in e for e in res["errors"]), msg=str(res["errors"]))

        # 2. 合法 7z 魔数头但载荷损坏无法解包时必须 fail-closed
        with tempfile.TemporaryDirectory(prefix="e2e-fake-7z-") as tmp:
            assets_dir = Path(tmp) / "public-release"
            create_complete_release_assets(assets_dir, self.VERSION)
            (assets_dir / f"DotIsle-{self.VERSION}-Portable.7z").write_bytes(
                e2e_cpp_release.SEVENZIP_MAGIC + b"\x00\x04corrupted-payload"
            )
            write_sha256_manifests(assets_dir, self.VERSION)
            res = e2e_cpp_release.check_assets_gate(assets_dir, self.VERSION)
            self.assertFalse(res["ok"])
            self.assertTrue(any("7z x 解包失败" in e for e in res["errors"]), msg=str(res["errors"]))

    def test_verify_installer_states_passes_clean_upgrade_corrupted_and_detects_regressions(self) -> None:
        version = self.VERSION

        def make_fake_runner(*, overwrite_settings: bool = False, keep_legacy: bool = False,
                             default_uninstall_purges: bool = False, purgedata_keeps: bool = False,
                             include_portable_marker: bool = False):
            def runner(cmd: list[str], **_kwargs) -> subprocess.CompletedProcess[str]:
                exe = Path(cmd[0])
                args = cmd[1:]
                dir_arg = next((a for a in args if a.startswith("/DIR=")), "")
                if dir_arg:
                    install_dir = Path(dir_arg[len("/DIR="):])
                    create_valid_runtime_tree(install_dir, version)
                    portable_marker = install_dir / "Portable.json"
                    if not include_portable_marker and portable_marker.exists():
                        portable_marker.unlink()
                    (install_dir / "unins000.exe").write_bytes(b"MZ-unins")
                    if not keep_legacy:
                        for legacy in e2e_cpp_release.LEGACY_INSTALLER_BINARIES:
                            lp = install_dir / legacy
                            if lp.exists():
                                lp.unlink()
                    if overwrite_settings:
                        data_dir = install_dir / "Data"
                        data_dir.mkdir(parents=True, exist_ok=True)
                        (data_dir / "settings.json").write_text('{"theme":"reset"}\n', encoding="utf-8")
                    return subprocess.CompletedProcess(cmd, 0, stdout="installed", stderr="")
                if exe.name.lower().startswith("unins"):
                    install_dir = exe.parent
                    is_purge = "/PURGEDATA" in args
                    for item in list(install_dir.iterdir()):
                        if item.name == "Data":
                            if (is_purge and not purgedata_keeps) or (not is_purge and default_uninstall_purges):
                                shutil.rmtree(item)
                        else:
                            if item.is_dir():
                                shutil.rmtree(item)
                            else:
                                item.unlink()
                    return subprocess.CompletedProcess(cmd, 0, stdout="uninstalled", stderr="")
                if "--module-check" in args or "--check-renderer-build" in args:
                    return subprocess.CompletedProcess(cmd, 0, stdout="ok", stderr="")
                return subprocess.CompletedProcess(cmd, 1, stdout="", stderr="unknown command")
            return runner

        def make_fake_probe(*, fail_corrupted: bool = False):
            def probe(exe: Path, _args: list[str], *, cwd: Path, **_kwargs) -> tuple[bool, str]:
                settings = cwd / "Data" / "settings.json"
                if fail_corrupted and settings.is_file() and b"broken_json" in settings.read_bytes():
                    return False, "corrupted config caused crash"
                return True, f"alive:{exe.name}"
            return probe

        with tempfile.TemporaryDirectory(prefix="e2e-inst-states-") as tmp:
            setup_exe = Path(tmp) / f"DotIsle-{version}-Setup.exe"
            setup_exe.write_bytes(b"MZ-setup-stub")

            # 正向：全部三态通过（安装目录按 installer_cpp.iss 契约不含 Portable.json）
            ok_res = e2e_cpp_release.verify_installer_states(
                setup_exe, version,
                run_cmd=make_fake_runner(),
                probe_process=make_fake_probe(),
                allow_non_windows_runner=True,
            )
            self.assertTrue(ok_res["ok"], msg=str(ok_res))

            # 负向 0：安装版目录误带 Portable.json 必须拦截
            bad_portable = e2e_cpp_release.verify_installer_states(
                setup_exe, version,
                run_cmd=make_fake_runner(include_portable_marker=True),
                probe_process=make_fake_probe(),
                allow_non_windows_runner=True,
            )
            self.assertFalse(bad_portable["ok"])
            self.assertTrue(any("Portable.json" in e for e in bad_portable["errors"]))

            # 负向 1：覆盖升级覆盖用户 Data/settings.json
            bad_settings = e2e_cpp_release.verify_installer_states(
                setup_exe, version,
                run_cmd=make_fake_runner(overwrite_settings=True),
                probe_process=make_fake_probe(),
                allow_non_windows_runner=True,
            )
            self.assertFalse(bad_settings["ok"])
            self.assertTrue(any("Data/settings.json" in e for e in bad_settings["errors"]))

            # 负向 2：覆盖升级未清理旧架构残留二进制
            bad_legacy = e2e_cpp_release.verify_installer_states(
                setup_exe, version,
                run_cmd=make_fake_runner(keep_legacy=True),
                probe_process=make_fake_probe(),
                allow_non_windows_runner=True,
            )
            self.assertFalse(bad_legacy["ok"])
            self.assertTrue(any("残留" in e for e in bad_legacy["errors"]))

            # 负向 3：默认卸载误删用户配置
            bad_def_unins = e2e_cpp_release.verify_installer_states(
                setup_exe, version,
                run_cmd=make_fake_runner(default_uninstall_purges=True),
                probe_process=make_fake_probe(),
                allow_non_windows_runner=True,
            )
            self.assertFalse(bad_def_unins["ok"])
            self.assertTrue(any("默认静默卸载误删" in e for e in bad_def_unins["errors"]))

            # 负向 4：/PURGEDATA 未清除 Data/settings.json
            bad_purge = e2e_cpp_release.verify_installer_states(
                setup_exe, version,
                run_cmd=make_fake_runner(purgedata_keeps=True),
                probe_process=make_fake_probe(),
                allow_non_windows_runner=True,
            )
            self.assertFalse(bad_purge["ok"])
            self.assertTrue(any("/PURGEDATA" in e for e in bad_purge["errors"]))

            # 负向 5：损坏配置启动崩溃
            bad_corrupt = e2e_cpp_release.verify_installer_states(
                setup_exe, version,
                run_cmd=make_fake_runner(),
                probe_process=make_fake_probe(fail_corrupted=True),
                allow_non_windows_runner=True,
            )
            self.assertFalse(bad_corrupt["ok"])
            self.assertTrue(any("损坏配置" in e for e in bad_corrupt["errors"]))

    def test_public_mirrors_rate_limit_backoff_and_manifest_strict_anonymous_download(self) -> None:
        version = self.VERSION
        manifest_name = f"LyricIsland-{version}-SHA256.txt"
        archive_name = f"LyricIsland-{version}-Portable.zip"

        with tempfile.TemporaryDirectory(prefix="e2e-mirror-429-") as tmp:
            root = Path(tmp)
            (root / manifest_name).write_bytes(b"sha256-content")
            (root / archive_name).write_bytes(b"archive-content")

            # 1. HTTP 429 带 Retry-After 退避重试后成功
            attempts = {"api": 0}
            slept: list[float] = []

            def open_with_429(request, *, timeout):
                if request.full_url.startswith("https://api.github.com/"):
                    attempts["api"] += 1
                    if attempts["api"] == 1:
                        hdrs = Message()
                        hdrs["Retry-After"] = "2"
                        raise urllib.error.HTTPError(request.full_url, 429, "Too Many Requests", hdrs, None)
                    payload = {
                        "assets": [
                            {"name": manifest_name, "browser_download_url": f"https://cdn.example/{manifest_name}"},
                            {"name": archive_name, "browser_download_url": f"https://cdn.example/{archive_name}"},
                        ]
                    }
                    return io.BytesIO(json.dumps(payload).encode())
                # 严格匿名校验：下载请求不得带 Authorization 头
                self.assertIsNone(request.get_header("Authorization"))
                name = request.full_url.rsplit("/", 1)[1]
                return io.BytesIO((root / name).read_bytes())

            with (
                patch.dict(os.environ, {"GITHUB_TOKEN": ""}, clear=False),
                patch.object(e2e_cpp_release.urllib.request, "urlopen", side_effect=open_with_429),
            ):
                res_429 = e2e_cpp_release.check_public_mirrors(
                    root, root, version, ["github"], sleep_fn=slept.append
                )
            self.assertTrue(res_429["ok"], msg=str(res_429))
            self.assertEqual(attempts["api"], 2)
            self.assertEqual(slept, [2.0])

            # 2. 使用 --publish-manifest 绕过限流元数据 API，直接执行严格匿名 SHA-256 下载校验
            pub_manifest = root / "gitee-manifest.json"
            pub_manifest.write_text(
                json.dumps(
                    {
                        "schema": "dotisle-mirror-publish-manifest-v1",
                        "version": version,
                        "tag": f"v{version}",
                        "channels": {
                            "gitee": {
                                "ok": True,
                                "assets": {
                                    manifest_name: f"https://gitee.com/heiamer/DotIsle/releases/download/v{version}/{manifest_name}",
                                    archive_name: f"https://gitee.com/heiamer/DotIsle/releases/download/v{version}/{archive_name}",
                                },
                            }
                        },
                    }
                ),
                encoding="utf-8",
            )
            seen_urls: list[str] = []

            def open_manifest_only(request, *, timeout):
                seen_urls.append(request.full_url)
                self.assertNotIn("/api/v5/", request.full_url, "使用 manifest 时不应再请求易限流元数据 API")
                self.assertIsNone(request.get_header("Authorization"))
                name = request.full_url.rsplit("/", 1)[1]
                return io.BytesIO((root / name).read_bytes())

            with patch.object(e2e_cpp_release.urllib.request, "urlopen", side_effect=open_manifest_only):
                res_mf = e2e_cpp_release.check_public_mirrors(
                    root, root, version, ["gitee"], publish_manifests=[pub_manifest]
                )
            self.assertTrue(res_mf["ok"], msg=str(res_mf))
            self.assertEqual(len(seen_urls), 2)

            # 3. 匿名下载返回 403 时必须 fail-closed
            def open_403(request, *, timeout):
                raise urllib.error.HTTPError(request.full_url, 403, "Forbidden", Message(), None)

            with patch.object(e2e_cpp_release.urllib.request, "urlopen", side_effect=open_403):
                res_403 = e2e_cpp_release.check_public_mirrors(
                    root, root, version, ["gitee"], publish_manifests=[pub_manifest], sleep_fn=lambda _: None
                )
            self.assertFalse(res_403["ok"])

    def test_truncated_7z_and_rogue_non_whitelist_dll_are_blocked(self) -> None:
        # 1. 14 字节截断 7z 归档（合法 6 字节魔数头 + 截断载荷）必须 fail-closed
        with tempfile.TemporaryDirectory(prefix="e2e-7z-trunc-") as tmp:
            assets_dir = Path(tmp) / "public-release"
            create_complete_release_assets(assets_dir, self.VERSION)
            (assets_dir / f"DotIsle-{self.VERSION}-Portable.7z").write_bytes(
                e2e_cpp_release.SEVENZIP_MAGIC + b"\x00\x04truncated"
            )
            write_sha256_manifests(assets_dir, self.VERSION)
            res = e2e_cpp_release.check_assets_gate(assets_dir, self.VERSION)
            self.assertFalse(res["ok"])
            self.assertTrue(
                any("Portable.7z" in e and ("损坏" in e or "解压" in e) for e in res["errors"]),
                msg=str(res["errors"]),
            )

        # 2. 注入非白名单 rogue_debug.dll 的兼容包与 7z 主包必须同时拦截
        with tempfile.TemporaryDirectory(prefix="e2e-rogue-dll-") as tmp:
            assets_dir = Path(tmp) / "public-release"
            create_complete_release_assets(assets_dir, self.VERSION, add_extra_binary="rogue_debug.dll")
            res = e2e_cpp_release.check_assets_gate(assets_dir, self.VERSION)
            self.assertFalse(res["ok"])
            joined = "\n".join(res["errors"])
            self.assertIn("rogue_debug.dll", joined)
            self.assertIn("非白名单二进制", joined)

        # 3. 缺少 7z 解压工具且无 py7zr 时必须 fail-closed
        with tempfile.TemporaryDirectory(prefix="e2e-no-7z-") as tmp:
            assets_dir = Path(tmp) / "public-release"
            create_complete_release_assets(assets_dir, self.VERSION)
            with (
                patch.object(e2e_cpp_release, "find_7z_executable", return_value=None),
                patch.dict(sys.modules, {"py7zr": None}),
            ):
                res = e2e_cpp_release.check_assets_gate(assets_dir, self.VERSION)
            self.assertFalse(res["ok"])
            self.assertTrue(any("7z" in e for e in res["errors"]), msg=str(res["errors"]))

    def test_public_mirrors_429_418_diagnostics_retry_after_and_token_fallback(self) -> None:
        version = self.VERSION
        all_assets = {
            f"DotIsle-{version}-SHA256.txt": b"dot-sha",
            f"DotIsle-{version}-Portable.7z": b"dot-7z",
            f"DotIsle-{version}-Setup.exe": b"dot-setup",
            f"LyricIsland-{version}-SHA256.txt": b"compat-sha",
            f"LyricIsland-{version}-Portable.zip": b"compat-zip",
        }
        metadata = {
            "assets": [
                {"name": name, "browser_download_url": f"https://gitcode.test/{name}"}
                for name in all_assets
            ]
        }

        with tempfile.TemporaryDirectory(prefix="e2e-mirror-diag-") as tmp:
            root = Path(tmp)
            for name, payload in all_assets.items():
                (root / name).write_bytes(payload)
            (root / "Assets").mkdir()
            (root / "Assets" / "UpdateSources.json").write_text(
                json.dumps({"gitcodeRepository": "Heiamer/DotIsle"}),
                encoding="utf-8",
            )

            # 1. 匿名 429 + Retry-After，无令牌时重试耗尽并记录 rate_limited_429
            sleeps: list[float] = []

            def always_429(request, *, timeout):
                hdrs = Message()
                hdrs["Retry-After"] = "2"
                raise urllib.error.HTTPError(request.full_url, 429, "Too Many Requests", hdrs, None)

            with (
                patch.dict(os.environ, {"GITCODE_TOKEN": ""}, clear=False),
                patch.object(e2e_cpp_release.urllib.request, "urlopen", side_effect=always_429),
            ):
                res_429 = e2e_cpp_release.check_public_mirrors(
                    root, root, version, ["gitcode"], max_retries=2, sleep_fn=sleeps.append
                )
            self.assertFalse(res_429["ok"])
            self.assertIn("rate_limited_429", res_429["platforms"]["gitcode"]["error_categories"])
            self.assertEqual(sleeps, [2.0])

            # 2. 匿名 418 WAF 拦截，提供 GITCODE_TOKEN 时自动回退成功且绝不泄露令牌值
            secret_token = "gc-super-secret-readonly-token-999"

            def waf_418_until_token(request, *, timeout):
                auth = request.get_header("Authorization")
                if auth != f"Bearer {secret_token}":
                    raise urllib.error.HTTPError(request.full_url, 418, "WAF Blocked", Message(), None)
                if request.full_url.startswith("https://api.gitcode.com/"):
                    return io.BytesIO(json.dumps(metadata).encode())
                return io.BytesIO(all_assets[request.full_url.rsplit("/", 1)[1]])

            with (
                patch.dict(os.environ, {"GITCODE_TOKEN": secret_token}, clear=False),
                patch.object(e2e_cpp_release.urllib.request, "urlopen", side_effect=waf_418_until_token),
            ):
                res_fallback = e2e_cpp_release.check_public_mirrors(
                    root, root, version, ["gitcode"], max_retries=3, sleep_fn=lambda _s: None
                )
            self.assertTrue(res_fallback["ok"], msg=str(res_fallback))
            self.assertTrue(res_fallback["platforms"]["gitcode"]["auth_fallback_used"])
            self.assertIn("waf_blocked_418", res_fallback["platforms"]["gitcode"]["error_categories"])
            self.assertNotIn(secret_token, json.dumps(res_fallback, ensure_ascii=False))

    def test_check_runtime_gate_and_run_live_smoke_with_stubs(self) -> None:
        with tempfile.TemporaryDirectory(prefix="e2e-rt-smoke-") as tmp:
            runtime_dir = Path(tmp) / "runtime"
            create_valid_runtime_tree(runtime_dir, self.VERSION)

            # 1. check_runtime_gate 正向、--module-check 失败及 Windows DLL 导出校验分支
            ok_proc = MagicMock(returncode=0, stderr="")
            fake_dll = MagicMock()
            for sym in e2e_cpp_release.REQUIRED_DESKTOP_EXPORTS:
                setattr(fake_dll, sym, object())
            with (
                patch.object(e2e_cpp_release.subprocess, "run", return_value=ok_proc),
                patch.object(e2e_cpp_release, "_is_windows", return_value=True),
                patch.object(e2e_cpp_release.os, "add_dll_directory", create=True),
                patch.object(e2e_cpp_release.ctypes, "WinDLL", create=True, return_value=fake_dll),
            ):
                rt_ok = e2e_cpp_release.check_runtime_gate(runtime_dir)
            self.assertTrue(rt_ok["ok"], msg=str(rt_ok))
            self.assertEqual(rt_ok["module_check_exit"], 0)
            self.assertEqual(rt_ok["desktop_exports_checked"], len(e2e_cpp_release.REQUIRED_DESKTOP_EXPORTS))

            bad_proc = MagicMock(returncode=1, stderr="module load error")
            with (
                patch.object(e2e_cpp_release.subprocess, "run", return_value=bad_proc),
                patch.object(e2e_cpp_release, "_is_windows", return_value=False),
            ):
                rt_bad = e2e_cpp_release.check_runtime_gate(runtime_dir)
            self.assertFalse(rt_bad["ok"])
            self.assertTrue(any("--module-check" in e for e in rt_bad["errors"]))

            # 2. run_live_smoke 正向：隔离参数 + ping/state + prepareUpdateExit 优雅退出
            captured_popen: dict[str, object] = {}

            class _FakeProc:
                def __init__(self, args, cwd, env, *, early_exit=None, exit_timeout=False):
                    captured_popen["args"] = args
                    captured_popen["env"] = env
                    self.pid = 42424
                    self._early_exit = early_exit
                    self._exit_timeout = exit_timeout
                    self._exited = early_exit is not None
                    self.terminated = False

                def poll(self):
                    return self._early_exit if self._exited else None

                def wait(self, timeout=None):
                    if self._exit_timeout and not self.terminated:
                        raise subprocess.TimeoutExpired(cmd="LyricIsland.exe", timeout=timeout or 1)
                    self._exited = True
                    return 0

                def terminate(self):
                    self.terminated = True

                def kill(self):
                    self.terminated = True

            def happy_pipe(pipe_name, command, value=None, **kwargs):
                if command == "ping":
                    return {"success": True}
                if command == "state":
                    return {"success": True, "version": self.VERSION}
                if command == "prepareUpdateExit":
                    return {"success": True}
                return {"success": False}

            with (
                patch.object(e2e_cpp_release, "_is_windows", return_value=True),
                patch.object(
                    e2e_cpp_release.subprocess,
                    "Popen",
                    side_effect=lambda args, cwd, env: _FakeProc(args, cwd, env),
                ),
            ):
                smoke_ok = e2e_cpp_release.run_live_smoke(
                    runtime_dir,
                    expected_version=f"{self.VERSION}-rc1",
                    pipe_request_fn=happy_pipe,
                    startup_timeout_s=1.0,
                    exit_timeout_s=1.0,
                    poll_interval_s=0.01,
                )
            self.assertTrue(smoke_ok["ok"], msg=str(smoke_ok))
            self.assertTrue(smoke_ok["ping_ok"])
            self.assertTrue(smoke_ok["state_ok"])
            self.assertEqual(smoke_ok["state_version"], self.VERSION)
            self.assertEqual(smoke_ok["expected_version"], self.VERSION)
            self.assertTrue(smoke_ok["graceful_exit"])
            self.assertIn("--data-dir", captured_popen["args"])
            self.assertIn("--startup", captured_popen["args"])
            self.assertEqual(captured_popen["env"]["DOTISLE_TEST_STORE"], "1")
            self.assertTrue(
                captured_popen["env"]["LYRICISLAND_TEST_PIPE"].startswith(e2e_cpp_release.SMOKE_PIPE_PREFIX)
            )

            # 2.5 run_live_smoke 版本不匹配与缺失分支（严禁回退或放行）
            for label, bad_state_ver in (("mismatch", "6.0.2"), ("missing", None), ("empty", "")):
                with self.subTest(case=label):
                    def bad_ver_pipe(pipe_name, command, value=None, *, _ver=bad_state_ver, **kwargs):
                        if command == "ping":
                            return {"success": True}
                        if command == "state":
                            resp: dict[str, object] = {"success": True}
                            if _ver is not None:
                                resp["version"] = _ver
                            return resp
                        return {"success": True}

                    with (
                        patch.object(e2e_cpp_release, "_is_windows", return_value=True),
                        patch.object(
                            e2e_cpp_release.subprocess,
                            "Popen",
                            side_effect=lambda args, cwd, env: _FakeProc(args, cwd, env),
                        ),
                    ):
                        smoke_bad_ver = e2e_cpp_release.run_live_smoke(
                            runtime_dir,
                            expected_version=self.VERSION,
                            pipe_request_fn=bad_ver_pipe,
                            startup_timeout_s=1.0,
                            exit_timeout_s=1.0,
                            poll_interval_s=0.01,
                        )
                    self.assertFalse(smoke_bad_ver["ok"], msg=str(smoke_bad_ver))
                    self.assertTrue(
                        any("state_version" in e and "不匹配" in e for e in smoke_bad_ver["errors"]),
                        msg=str(smoke_bad_ver),
                    )

            # 3. run_live_smoke 提前崩溃分支
            with (
                patch.object(e2e_cpp_release, "_is_windows", return_value=True),
                patch.object(
                    e2e_cpp_release.subprocess,
                    "Popen",
                    side_effect=lambda args, cwd, env: _FakeProc(args, cwd, env, early_exit=1073741819),
                ),
            ):
                smoke_crash = e2e_cpp_release.run_live_smoke(
                    runtime_dir,
                    pipe_request_fn=happy_pipe,
                    startup_timeout_s=0.5,
                    exit_timeout_s=0.5,
                    poll_interval_s=0.01,
                )
            self.assertFalse(smoke_crash["ok"])
            self.assertTrue(any("提前异常退出" in e for e in smoke_crash["errors"]))

            # 4. run_live_smoke 优雅退出超时分支
            with (
                patch.object(e2e_cpp_release, "_is_windows", return_value=True),
                patch.object(
                    e2e_cpp_release.subprocess,
                    "Popen",
                    side_effect=lambda args, cwd, env: _FakeProc(args, cwd, env, exit_timeout=True),
                ),
            ):
                smoke_hang = e2e_cpp_release.run_live_smoke(
                    runtime_dir,
                    pipe_request_fn=happy_pipe,
                    startup_timeout_s=0.5,
                    exit_timeout_s=0.1,
                    poll_interval_s=0.01,
                )
            self.assertFalse(smoke_hang["ok"])
            self.assertTrue(any("未完成优雅退出" in e for e in smoke_hang["errors"]))

    def test_domestic_mirrors_check_ota_pair_even_with_full_public_assets_dir(self) -> None:
        """当 --assets 目录包含全部 5 项公开产物时，国内镜像只校验 2 个 OTA 附件并命中 publish_manifest 直链。"""
        version = self.VERSION
        with tempfile.TemporaryDirectory(prefix="e2e-domestic-ota-pair-") as tmp:
            root = Path(tmp)
            assets_dir = root / "public-release"
            assets_dir.mkdir()
            (root / "Assets").mkdir()
            (root / "Assets" / "UpdateSources.json").write_text(
                json.dumps(
                    {
                        "githubRepository": "Heiamer/DotIsle",
                        "giteeRepository": "Heiamer/DotIsle",
                        "gitcodeRepository": "Heiamer/DotIsle",
                    }
                ),
                encoding="utf-8",
            )
            payloads = {
                f"DotIsle-{version}-SHA256.txt": b"dotisle-sha-list\n",
                f"DotIsle-{version}-Portable.7z": b"7z-fake-payload",
                f"DotIsle-{version}-Setup.exe": b"setup-fake-payload",
                f"LyricIsland-{version}-SHA256.txt": b"ota-sha-list\n",
                f"LyricIsland-{version}-Portable.zip": b"ota-zip-payload",
            }
            for name, raw in payloads.items():
                (assets_dir / name).write_bytes(raw)

            pub_manifest = root / "gitee-manifest.json"
            pub_manifest.write_text(
                json.dumps(
                    {
                        "schema": "dotisle-mirror-publish-manifest-v1",
                        "version": version,
                        "tag": f"v{version}",
                        "channels": {
                            "gitee": {
                                "ok": True,
                                "assets": {
                                    f"LyricIsland-{version}-SHA256.txt": "https://gitee.com/dl/sha.txt",
                                    f"LyricIsland-{version}-Portable.zip": "https://gitee.com/dl/ota.zip",
                                },
                            }
                        },
                    }
                ),
                encoding="utf-8",
            )

            seen_urls: list[str] = []

            class _Resp:
                def __init__(self, data: bytes) -> None:
                    self._stream = io.BytesIO(data)

                def read(self, size: int = -1) -> bytes:
                    return self._stream.read(size)

                def __enter__(self) -> _Resp:
                    return self

                def __exit__(self, *args: object) -> None:
                    return None

            def fake_open(req: object, timeout: int = 20) -> _Resp:
                url = getattr(req, "full_url", str(req))
                seen_urls.append(url)
                if url == "https://gitee.com/dl/sha.txt":
                    return _Resp(payloads[f"LyricIsland-{version}-SHA256.txt"])
                if url == "https://gitee.com/dl/ota.zip":
                    return _Resp(payloads[f"LyricIsland-{version}-Portable.zip"])
                raise AssertionError(f"unexpected metadata or extra asset request: {url}")

            with patch.object(e2e_cpp_release.urllib.request, "urlopen", side_effect=fake_open):
                res = e2e_cpp_release.check_public_mirrors(
                    root,
                    assets_dir,
                    version,
                    ["gitee"],
                    publish_manifests=[pub_manifest],
                )
            self.assertTrue(res["ok"], msg=str(res))
            gitee_res = res["platforms"]["gitee"]
            self.assertEqual(gitee_res["url_source"], "publish_manifest")
            self.assertEqual(
                set(gitee_res["checked_assets"].keys()),
                {f"LyricIsland-{version}-SHA256.txt", f"LyricIsland-{version}-Portable.zip"},
            )
            self.assertEqual(len(seen_urls), 2)


    def test_gitcode_http_418_fallback_sends_bearer_and_private_token_and_fail_closed_cases(self) -> None:
        """GitCode 首次匿名下载返回 418 时降级同时携带 Authorization: Bearer 与 PRIVATE-TOKEN；无令牌或 403 维持 fail-closed。"""
        version = self.VERSION
        zip_name = f"LyricIsland-{version}-Portable.zip"
        sha_name = f"LyricIsland-{version}-SHA256.txt"
        zip_bytes = b"PK\x03\x04gitcode-ota-zip-payload"
        sha_bytes = f"{hashlib.sha256(zip_bytes).hexdigest()}  {zip_name}\n".encode()

        with tempfile.TemporaryDirectory(prefix="e2e-gitcode-418-") as tmp:
            root = Path(tmp)
            assets_dir = root / "mirror-ota"
            assets_dir.mkdir()
            (assets_dir / zip_name).write_bytes(zip_bytes)
            (assets_dir / sha_name).write_bytes(sha_bytes)
            (root / "Assets").mkdir()
            (root / "Assets" / "UpdateSources.json").write_text(
                json.dumps({"gitcodeRepository": "Heiamer/DotIsle"}),
                encoding="utf-8",
            )
            manifest = root / "gitcode-manifest.json"
            manifest.write_text(
                json.dumps(
                    {
                        "schema": "dotisle-mirror-publish-manifest-v1",
                        "version": version,
                        "tag": f"v{version}",
                        "channels": {
                            "gitcode": {
                                "ok": True,
                                "assets": {
                                    zip_name: f"https://gitcode.com/Heiamer/DotIsle/releases/download/v{version}/{zip_name}",
                                    sha_name: f"https://gitcode.com/Heiamer/DotIsle/releases/download/v{version}/{sha_name}",
                                },
                            }
                        },
                    }
                ),
                encoding="utf-8",
            )
            payloads = {zip_name: zip_bytes, sha_name: sha_bytes}
            release_meta = json.dumps({"tag_name": f"v{version}", "assets": []}).encode("utf-8")

            # 1. 有 GITCODE_TOKEN：首次匿名返回 418，降级重试同时携带 Authorization: Bearer 与 PRIVATE-TOKEN
            seen_headers: list[tuple[str, dict[str, str]]] = []

            def open_418_then_ok(request, *, timeout):
                if request.full_url.endswith(f"/releases/tags/v{version}"):
                    return io.BytesIO(release_meta)
                name = request.full_url.rsplit("/", 1)[1]
                hdrs = {k.lower(): v for k, v in request.header_items()}
                seen_headers.append((name, hdrs))
                if "authorization" not in hdrs and "private-token" not in hdrs:
                    raise urllib.error.HTTPError(request.full_url, 418, "WAF Blocked", Message(), None)
                if hdrs.get("authorization") != "Bearer gc-readonly-tok" or hdrs.get("private-token") != "gc-readonly-tok":
                    raise urllib.error.HTTPError(request.full_url, 401, "Missing Dual Auth Headers", Message(), None)
                return io.BytesIO(payloads[name])

            with (
                patch.dict(os.environ, {"GITCODE_TOKEN": "gc-readonly-tok"}, clear=False),
                patch.object(e2e_cpp_release.urllib.request, "urlopen", side_effect=open_418_then_ok),
            ):
                ok_res = e2e_cpp_release.check_public_mirrors(
                    root,
                    assets_dir,
                    version,
                    ["gitcode"],
                    publish_manifests=[manifest],
                    max_attempts=2,
                    sleep_fn=lambda _s: None,
                )
            self.assertTrue(ok_res["ok"], msg=str(ok_res))
            self.assertTrue(ok_res["platforms"]["gitcode"]["auth_fallback_used"])
            # 每个附件首请求必须严格匿名，第二次请求同时携带双头
            self.assertEqual(len(seen_headers), 4)
            self.assertNotIn("authorization", seen_headers[0][1])
            self.assertNotIn("private-token", seen_headers[0][1])
            self.assertEqual(seen_headers[1][1].get("authorization"), "Bearer gc-readonly-tok")
            self.assertEqual(seen_headers[1][1].get("private-token"), "gc-readonly-tok")

            # 2. 无 GITCODE_TOKEN：418 必须 fail-closed，不得触发令牌降级
            def always_418(request, *, timeout):
                if request.full_url.endswith(f"/releases/tags/v{version}"):
                    return io.BytesIO(release_meta)
                hdrs = {k.lower(): v for k, v in request.header_items()}
                self.assertNotIn("authorization", hdrs)
                self.assertNotIn("private-token", hdrs)
                raise urllib.error.HTTPError(request.full_url, 418, "WAF Blocked", Message(), None)

            with (
                patch.dict(os.environ, {"GITCODE_TOKEN": ""}, clear=False),
                patch.object(e2e_cpp_release.urllib.request, "urlopen", side_effect=always_418),
            ):
                no_tok_res = e2e_cpp_release.check_public_mirrors(
                    root,
                    assets_dir,
                    version,
                    ["gitcode"],
                    publish_manifests=[manifest],
                    max_attempts=2,
                    sleep_fn=lambda _s: None,
                )
            self.assertFalse(no_tok_res["ok"])
            self.assertFalse(no_tok_res["platforms"]["gitcode"]["auth_fallback_used"])

            # 3. 附件下载返回 HTTP 403：即使存在 GITCODE_TOKEN 也严禁令牌绕过，保持 fail-closed
            def always_403(request, *, timeout):
                if request.full_url.endswith(f"/releases/tags/v{version}"):
                    return io.BytesIO(release_meta)
                hdrs = {k.lower(): v for k, v in request.header_items()}
                self.assertNotIn("authorization", hdrs)
                self.assertNotIn("private-token", hdrs)
                raise urllib.error.HTTPError(request.full_url, 403, "Forbidden", Message(), None)

            with (
                patch.dict(os.environ, {"GITCODE_TOKEN": "gc-readonly-tok"}, clear=False),
                patch.object(e2e_cpp_release.urllib.request, "urlopen", side_effect=always_403),
            ):
                forbidden_res = e2e_cpp_release.check_public_mirrors(
                    root,
                    assets_dir,
                    version,
                    ["gitcode"],
                    publish_manifests=[manifest],
                    max_attempts=2,
                    sleep_fn=lambda _s: None,
                )
            self.assertFalse(forbidden_res["ok"])
            self.assertFalse(forbidden_res["platforms"]["gitcode"]["auth_fallback_used"])


if __name__ == "__main__":
    unittest.main()
