#!/usr/bin/env python3
"""build/e2e_cpp_release.py 发布验收门禁（fail-closed）跨平台单元测试。"""

from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch

REPO_ROOT = Path(__file__).resolve().parent.parent
BUILD_DIR = REPO_ROOT / "build"
if str(BUILD_DIR) not in sys.path:
    sys.path.insert(0, str(BUILD_DIR))

import e2e_cpp_release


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


def create_complete_release_assets(
    assets_dir: Path,
    version: str,
    *,
    drop_runtime_rel: str | None = None,
    add_forbidden_binary: str | None = None,
    corrupt_inventory_hash: bool = False,
) -> None:
    """构造完整有效的发布产物目录（含 Portable.zip、Portable.7z、Source.zip、Setup.exe 及双套 SHA-256 清单）。"""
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

        if corrupt_inventory_hash:
            inv_path = stage_root / "Assets" / "RuntimeFiles.json"
            inv = json.loads(inv_path.read_text(encoding="utf-8"))
            inv["files"]["LyricIsland.exe"] = "0" * 64
            inv_path.write_text(json.dumps(inv, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

        compat_zip = assets_dir / f"LyricIsland-{version}-Portable.zip"
        with zipfile.ZipFile(compat_zip, "w", compression=zipfile.ZIP_DEFLATED) as zf:
            for p in sorted(stage_root.rglob("*")):
                if p.is_file():
                    zf.write(p, f"LyricIsland-{version}/{p.relative_to(stage_root).as_posix()}")

        # 7z 主便携包：使用真实 7z 命令打包完整运行时目录（供真实 7z x 解包验收）
        sevenzip = e2e_cpp_release._find_sevenzip_exe()
        if not sevenzip:
            raise RuntimeError("测试环境缺少 7z 可执行文件，无法生成测试用 Portable.7z")
        portable_7z = assets_dir / f"DotIsle-{version}-Portable.7z"
        dot_stage_root = Path(stage_tmp) / f"DotIsle-{version}"
        import shutil as _shutil

        _shutil.copytree(stage_root, dot_stage_root)
        proc = subprocess.run(
            [sevenzip, "a", "-t7z", "-mx=1", str(portable_7z), f"DotIsle-{version}"],
            cwd=stage_tmp,
            capture_output=True,
            text=True,
            check=False,
        )
        if proc.returncode != 0 or not portable_7z.is_file():
            raise RuntimeError(f"7z 打包测试归档失败: {proc.stdout}\n{proc.stderr}")

    # 源码 ZIP 归档
    source_zip = assets_dir / f"DotIsle-{version}-Source.zip"
    with zipfile.ZipFile(source_zip, "w", compression=zipfile.ZIP_DEFLATED) as szf:
        szf.writestr(f"DotIsle-{version}-Source/CMakeLists.txt", "project(island_core VERSION 5.6.4)\n")

    # 安装器可执行产物（PE MZ 头 + 非空载荷）
    (assets_dir / f"DotIsle-{version}-Setup.exe").write_bytes(b"MZ\x90\x00dotisle-setup-stub")

    # 发布说明与双套 SHA-256 清单
    (assets_dir / f"DotIsle-{version}-Notes.md").write_text(f"# DotIsle v{version}\n", encoding="utf-8")
    write_sha256_manifests(assets_dir, version)


class E2eCppReleaseAssetsGateTests(unittest.TestCase):
    def test_public_mirror_checks_both_ota_assets(self) -> None:
        version = "6.0.0"
        manifest = f"LyricIsland-{version}-SHA256.txt"
        archive = f"LyricIsland-{version}-Portable.zip"
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / manifest).write_bytes(b"checksum")
            (root / archive).write_bytes(b"archive")
            for remote in ({manifest: b"checksum"}, {manifest: b"checksum", archive: b"bad"},
                           {manifest: b"checksum", archive: b"archive"}):
                with self.subTest(assets=remote):
                    metadata = {"assets": [{"name": name, "browser_download_url": f"https://example.test/{name}"}
                                           for name in remote]}

                    def open_asset(request, *, timeout):
                        import io

                        if request.full_url.startswith("https://api.github.com/"):
                            return io.BytesIO(json.dumps(metadata).encode())
                        return io.BytesIO(remote[request.full_url.rsplit("/", 1)[1]])

                    with patch.object(e2e_cpp_release.urllib.request, "urlopen", side_effect=open_asset):
                        result = e2e_cpp_release.check_public_mirrors(root, root, version, ["github"])
                    self.assertEqual(result["ok"], remote.get(archive) == b"archive")

    VERSION = "6.0.0"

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
            with patch.object(e2e_cpp_release, "_find_sevenzip_exe", return_value=None):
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
                             default_uninstall_purges: bool = False, purgedata_keeps: bool = False):
            def runner(cmd: list[str], **_kwargs) -> subprocess.CompletedProcess[str]:
                exe = Path(cmd[0])
                args = cmd[1:]
                dir_arg = next((a for a in args if a.startswith("/DIR=")), "")
                if dir_arg:
                    install_dir = Path(dir_arg[len("/DIR="):])
                    create_valid_runtime_tree(install_dir, version)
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
                                import shutil as _shutil
                                _shutil.rmtree(item)
                        else:
                            if item.is_dir():
                                import shutil as _shutil
                                _shutil.rmtree(item)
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

            # 正向：全部三态通过
            ok_res = e2e_cpp_release.verify_installer_states(
                setup_exe, version,
                run_cmd=make_fake_runner(),
                probe_process=make_fake_probe(),
                allow_non_windows_runner=True,
            )
            self.assertTrue(ok_res["ok"], msg=str(ok_res))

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
        import io
        import urllib.error
        from email.message import Message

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

            with patch.object(e2e_cpp_release.urllib.request, "urlopen", side_effect=open_with_429):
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


if __name__ == "__main__":
    unittest.main()
