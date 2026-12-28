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

    # 7z 主便携包（合法 7z 魔数头 + 非空载荷）
    (assets_dir / f"DotIsle-{version}-Portable.7z").write_bytes(
        e2e_cpp_release.SEVENZIP_MAGIC + b"\x00\x04dummy-7z-payload"
    )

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


if __name__ == "__main__":
    unittest.main()
