#!/usr/bin/env python3
"""build/e2e_cpp_release.py 发布验收门禁（fail-closed）跨平台单元测试。"""

from __future__ import annotations

import hashlib
import http.server
import json
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import zipfile
from pathlib import Path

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
    VERSION = "5.6.4"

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


class _MockMirrorHTTPServer:
    """本地 ThreadingHTTPServer，模拟 GitHub / GitCode / Gitee Release API 与二进制归档流式下载。"""

    def __init__(
        self,
        *,
        routes: dict[str, tuple[int, bytes, dict[str, str]]],
        delay_paths: dict[str, float] | None = None,
    ) -> None:
        self.routes = routes
        self.delay_paths = delay_paths or {}
        self.requested_paths: list[str] = []
        parent = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self) -> None:
                parent.requested_paths.append(self.path)
                delay = parent.delay_paths.get(self.path, 0.0)
                if delay > 0:
                    time.sleep(delay)
                entry = parent.routes.get(self.path)
                if entry is None:
                    self.send_response(404)
                    self.send_header("Content-Length", "9")
                    self.end_headers()
                    self.wfile.write(b"not found")
                    return
                status, body, extra_headers = entry
                self.send_response(status)
                if "Content-Length" not in extra_headers:
                    self.send_header("Content-Length", str(len(body)))
                for hk, hv in extra_headers.items():
                    if hk == "Content-Length" and hv == "":
                        continue
                    self.send_header(hk, hv)
                self.end_headers()
                try:
                    self.wfile.write(body)
                except (BrokenPipeError, ConnectionResetError):
                    self.close_connection = True

            def log_message(self, format: str, *args: object) -> None:
                return None

        self._server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.port = self._server.server_address[1]
        self._thread = threading.Thread(target=self._server.serve_forever, daemon=True)

    @property
    def base_url(self) -> str:
        return f"http://127.0.0.1:{self.port}"

    def __enter__(self) -> _MockMirrorHTTPServer:
        self._thread.start()
        return self

    def __exit__(self, exc_type: object, exc: object, tb: object) -> None:
        self._server.shutdown()
        self._server.server_close()
        self._thread.join(timeout=5)


class E2eCppReleasePublicMirrorsTests(unittest.TestCase):
    VERSION = "5.6.4"

    def _build_routes_for_assets(
        self,
        assets_dir: Path,
        base_url: str,
        *,
        github_names: list[str] | None = None,
        mirror_names: list[str] | None = None,
        override_bytes: dict[str, bytes] | None = None,
        override_headers: dict[str, dict[str, str]] | None = None,
        missing_download_paths: set[str] | None = None,
    ) -> dict[str, tuple[int, bytes, dict[str, str]]]:
        ver = self.VERSION
        gh_list = (
            github_names
            if github_names is not None
            else [
                f"DotIsle-{ver}-Portable.7z",
                f"LyricIsland-{ver}-Portable.zip",
                f"DotIsle-{ver}-Source.zip",
                f"DotIsle-{ver}-Setup.exe",
                f"DotIsle-{ver}-SHA256.txt",
                f"LyricIsland-{ver}-SHA256.txt",
            ]
        )
        m_list = (
            mirror_names
            if mirror_names is not None
            else [
                f"LyricIsland-{ver}-Portable.zip",
                f"LyricIsland-{ver}-SHA256.txt",
            ]
        )
        ov_bytes = override_bytes or {}
        ov_headers = override_headers or {}
        missing_dl = missing_download_paths or set()

        routes: dict[str, tuple[int, bytes, dict[str, str]]] = {}

        def make_release_json(names: list[str], prefix: str) -> bytes:
            payload = {
                "tag_name": f"v{ver}",
                "assets": [
                    {
                        "name": name,
                        "browser_download_url": f"{base_url}/{prefix}/download/{name}",
                    }
                    for name in names
                ],
            }
            return json.dumps(payload).encode("utf-8")

        routes[f"/github/releases/tags/v{ver}"] = (
            200,
            make_release_json(gh_list, "github"),
            {"Content-Type": "application/json"},
        )
        routes[f"/gitcode/releases/tags/v{ver}"] = (
            200,
            make_release_json(m_list, "gitcode"),
            {"Content-Type": "application/json"},
        )
        routes[f"/gitee/releases/tags/v{ver}"] = (
            200,
            make_release_json(m_list, "gitee"),
            {"Content-Type": "application/json"},
        )

        for prefix, names in (("github", gh_list), ("gitcode", m_list), ("gitee", m_list)):
            for name in names:
                dl_path = f"/{prefix}/download/{name}"
                if dl_path in missing_dl:
                    continue
                raw = ov_bytes[dl_path] if dl_path in ov_bytes else (assets_dir / name).read_bytes()
                headers = {"Content-Type": "application/octet-stream"}
                headers.update(ov_headers.get(dl_path, {}))
                routes[dl_path] = (200, raw, headers)

        return routes

    def test_public_mirrors_full_streaming_verification_passes(self) -> None:
        with tempfile.TemporaryDirectory(prefix="e2e-mirrors-ok-") as tmp:
            assets_dir = Path(tmp) / "public-release"
            create_complete_release_assets(assets_dir, self.VERSION)

            with _MockMirrorHTTPServer(routes={}) as srv:
                srv.routes.update(self._build_routes_for_assets(assets_dir, srv.base_url))
                overrides = {
                    "github": f"{srv.base_url}/github/releases/tags/{{tag}}",
                    "gitcode": f"{srv.base_url}/gitcode/releases/tags/{{tag}}",
                    "gitee": f"{srv.base_url}/gitee/releases/tags/{{tag}}",
                }
                res = e2e_cpp_release.check_public_mirrors(
                    REPO_ROOT,
                    assets_dir,
                    self.VERSION,
                    ["github", "gitcode", "gitee"],
                    api_base_overrides=overrides,
                )
                self.assertTrue(res["ok"], msg=str(res))
                gh_checked = res["platforms"]["github"]["checked_assets"]
                self.assertEqual(len(gh_checked), 6)
                self.assertTrue(all(gh_checked.values()), msg=str(gh_checked))
                self.assertIn(f"/github/download/DotIsle-{self.VERSION}-Setup.exe", srv.requested_paths)
                self.assertIn(f"/github/download/DotIsle-{self.VERSION}-Portable.7z", srv.requested_paths)
                self.assertIn(f"/gitcode/download/LyricIsland-{self.VERSION}-Portable.zip", srv.requested_paths)
                self.assertIn(f"/gitee/download/LyricIsland-{self.VERSION}-Portable.zip", srv.requested_paths)

                # 即使未提供本地 assets 目录，也必须依据远端清单完成全量二进制流式校验
                res_remote_only = e2e_cpp_release.check_public_mirrors(
                    REPO_ROOT,
                    None,
                    self.VERSION,
                    ["github", "gitee"],
                    api_base_overrides=overrides,
                )
                self.assertTrue(res_remote_only["ok"], msg=str(res_remote_only))

    def test_public_mirrors_empty_assets_list_fails_closed(self) -> None:
        with _MockMirrorHTTPServer(routes={}) as srv:
            srv.routes[f"/github/releases/tags/v{self.VERSION}"] = (
                200,
                json.dumps({"tag_name": f"v{self.VERSION}", "assets": []}).encode("utf-8"),
                {"Content-Type": "application/json"},
            )
            srv.routes[f"/gitee/releases/tags/v{self.VERSION}"] = (
                200,
                json.dumps({"tag_name": f"v{self.VERSION}", "assets": None}).encode("utf-8"),
                {"Content-Type": "application/json"},
            )
            res = e2e_cpp_release.check_public_mirrors(
                REPO_ROOT,
                None,
                self.VERSION,
                ["github", "gitee"],
                api_base_overrides={
                    "github": f"{srv.base_url}/github/releases/tags/{{tag}}",
                    "gitee": f"{srv.base_url}/gitee/releases/tags/{{tag}}",
                },
            )
            self.assertFalse(res["ok"])
            self.assertFalse(res["platforms"]["github"]["ok"])
            self.assertFalse(res["platforms"]["gitee"]["ok"])
            self.assertTrue(any("附件列表为空" in e for e in res["platforms"]["github"]["errors"]))
            self.assertTrue(any("附件列表为空" in e for e in res["platforms"]["gitee"]["errors"]))

    def test_public_mirrors_missing_expected_artifact_fails_closed(self) -> None:
        with tempfile.TemporaryDirectory(prefix="e2e-mirrors-miss-") as tmp:
            assets_dir = Path(tmp) / "public-release"
            create_complete_release_assets(assets_dir, self.VERSION)
            ver = self.VERSION

            with _MockMirrorHTTPServer(routes={}) as srv:
                # github 缺少 Setup.exe，gitee 仅保留清单缺少 Portable.zip
                srv.routes.update(
                    self._build_routes_for_assets(
                        assets_dir,
                        srv.base_url,
                        github_names=[
                            f"DotIsle-{ver}-Portable.7z",
                            f"LyricIsland-{ver}-Portable.zip",
                            f"DotIsle-{ver}-Source.zip",
                            f"DotIsle-{ver}-SHA256.txt",
                            f"LyricIsland-{ver}-SHA256.txt",
                        ],
                        mirror_names=[f"LyricIsland-{ver}-SHA256.txt"],
                    )
                )
                res = e2e_cpp_release.check_public_mirrors(
                    REPO_ROOT,
                    assets_dir,
                    ver,
                    ["github", "gitee"],
                    api_base_overrides={
                        "github": f"{srv.base_url}/github/releases/tags/{{tag}}",
                        "gitee": f"{srv.base_url}/gitee/releases/tags/{{tag}}",
                    },
                )
                self.assertFalse(res["ok"])
                self.assertFalse(res["platforms"]["github"]["ok"])
                self.assertFalse(res["platforms"]["gitee"]["ok"])
                self.assertTrue(
                    any(f"DotIsle-{ver}-Setup.exe" in e for e in res["platforms"]["github"]["errors"]),
                    msg=str(res["platforms"]["github"]["errors"]),
                )
                self.assertTrue(
                    any(f"LyricIsland-{ver}-Portable.zip" in e for e in res["platforms"]["gitee"]["errors"]),
                    msg=str(res["platforms"]["gitee"]["errors"]),
                )

    def test_public_mirrors_tampered_or_truncated_binary_fails_closed(self) -> None:
        with tempfile.TemporaryDirectory(prefix="e2e-mirrors-tamper-") as tmp:
            assets_dir = Path(tmp) / "public-release"
            create_complete_release_assets(assets_dir, self.VERSION)
            ver = self.VERSION
            orig_setup = (assets_dir / f"DotIsle-{ver}-Setup.exe").read_bytes()
            orig_zip = (assets_dir / f"LyricIsland-{ver}-Portable.zip").read_bytes()

            with _MockMirrorHTTPServer(routes={}) as srv:
                # 1. github Setup.exe 单字节篡改（清单未变，旧实现会假阳性放行）
                tampered_setup = orig_setup[:-1] + bytes([orig_setup[-1] ^ 0xFF])
                # 2. gitee Portable.zip 截断一半字节
                truncated_zip = orig_zip[: max(1, len(orig_zip) // 2)]
                srv.routes.update(
                    self._build_routes_for_assets(
                        assets_dir,
                        srv.base_url,
                        override_bytes={
                            f"/github/download/DotIsle-{ver}-Setup.exe": tampered_setup,
                            f"/gitee/download/LyricIsland-{ver}-Portable.zip": truncated_zip,
                        },
                    )
                )
                res = e2e_cpp_release.check_public_mirrors(
                    REPO_ROOT,
                    assets_dir,
                    ver,
                    ["github", "gitee"],
                    api_base_overrides={
                        "github": f"{srv.base_url}/github/releases/tags/{{tag}}",
                        "gitee": f"{srv.base_url}/gitee/releases/tags/{{tag}}",
                    },
                )
                self.assertFalse(res["ok"])
                self.assertFalse(res["platforms"]["github"]["ok"])
                self.assertFalse(res["platforms"]["github"]["checked_assets"][f"DotIsle-{ver}-Setup.exe"])
                self.assertTrue(
                    any("哈希" in e and "Setup.exe" in e for e in res["platforms"]["github"]["errors"]),
                    msg=str(res["platforms"]["github"]["errors"]),
                )
                self.assertFalse(res["platforms"]["gitee"]["ok"])
                self.assertFalse(res["platforms"]["gitee"]["checked_assets"][f"LyricIsland-{ver}-Portable.zip"])
                self.assertTrue(
                    any("哈希" in e and "Portable.zip" in e for e in res["platforms"]["gitee"]["errors"]),
                    msg=str(res["platforms"]["gitee"]["errors"]),
                )

    def test_public_mirrors_http_404_and_timeout_fail_closed(self) -> None:
        with tempfile.TemporaryDirectory(prefix="e2e-mirrors-neterr-") as tmp:
            assets_dir = Path(tmp) / "public-release"
            create_complete_release_assets(assets_dir, self.VERSION)
            ver = self.VERSION

            with _MockMirrorHTTPServer(
                routes={},
                delay_paths={f"/gitee/releases/tags/v{ver}": 1.2},
            ) as srv:
                # github 二进制归档下载返回 404；gitcode API 直接返回 404；gitee 响应超时
                srv.routes.update(
                    self._build_routes_for_assets(
                        assets_dir,
                        srv.base_url,
                        missing_download_paths={f"/github/download/DotIsle-{ver}-Portable.7z"},
                    )
                )
                srv.routes.pop(f"/gitcode/releases/tags/v{ver}", None)
                res = e2e_cpp_release.check_public_mirrors(
                    REPO_ROOT,
                    assets_dir,
                    ver,
                    ["github", "gitcode", "gitee"],
                    api_base_overrides={
                        "github": f"{srv.base_url}/github/releases/tags/{{tag}}",
                        "gitcode": f"{srv.base_url}/gitcode/releases/tags/{{tag}}",
                        "gitee": f"{srv.base_url}/gitee/releases/tags/{{tag}}",
                    },
                    timeout=0.25,
                    download_timeout=0.5,
                )
                self.assertFalse(res["ok"])
                self.assertFalse(res["platforms"]["github"]["ok"])
                self.assertTrue(
                    any("404" in e or "Portable.7z" in e for e in res["platforms"]["github"]["errors"]),
                    msg=str(res["platforms"]["github"]["errors"]),
                )
                self.assertFalse(res["platforms"]["gitcode"]["ok"])
                self.assertTrue(
                    any("404" in e for e in res["platforms"]["gitcode"]["errors"]),
                    msg=str(res["platforms"]["gitcode"]["errors"]),
                )
                self.assertFalse(res["platforms"]["gitee"]["ok"])
                self.assertTrue(
                    any("timed out" in e.lower() or "timeout" in e.lower() for e in res["platforms"]["gitee"]["errors"]),
                    msg=str(res["platforms"]["gitee"]["errors"]),
                )


class TestPublicMirrorsAdversarialRedTeam(unittest.TestCase):
    """红队对抗性测试：覆盖清单路径穿越、大小写冲突、伪造 Content-Length、截断流、HTML 冒充二进制与畸形输入。"""

    VERSION = "5.6.4"

    def test_blocks_manifest_path_traversal_and_illegal_filenames(self) -> None:
        fake_hash = "a" * 64
        evil_names = [
            "../evil.exe",
            r"..\evil.exe",
            "/etc/passwd",
            r"C:\evil.exe",
            "sub/nested.zip",
            "..",
            ".",
        ]
        for bad_name in evil_names:
            with self.subTest(bad_name=bad_name):
                entries, invalid = e2e_cpp_release.parse_sha256_manifest_text_strict(
                    f"{fake_hash}  {bad_name}\n"
                )
                self.assertEqual(entries, {})
                self.assertEqual(len(invalid), 1)

        # 端到端镜像回验中清单夹带路径穿越行必须拦截
        with tempfile.TemporaryDirectory(prefix="e2e-redteam-trav-") as tmp:
            assets_dir = Path(tmp) / "public-release"
            create_complete_release_assets(assets_dir, self.VERSION)
            ver = self.VERSION
            orig_mf = (assets_dir / f"LyricIsland-{ver}-SHA256.txt").read_text(encoding="utf-8")
            poisoned_mf = (orig_mf + f"{fake_hash}  ../evil.exe\n").encode("utf-8")
            with _MockMirrorHTTPServer(routes={}) as srv:
                srv.routes.update(
                    E2eCppReleasePublicMirrorsTests()._build_routes_for_assets(
                        assets_dir,
                        srv.base_url,
                        override_bytes={f"/gitee/download/LyricIsland-{ver}-SHA256.txt": poisoned_mf},
                    )
                )
                res = e2e_cpp_release.check_public_mirrors(
                    REPO_ROOT,
                    None,
                    ver,
                    ["gitee"],
                    api_base_overrides={"gitee": f"{srv.base_url}/gitee/releases/tags/{{tag}}"},
                )
                self.assertFalse(res["ok"])
                self.assertTrue(
                    any("非法校验行" in e for e in res["platforms"]["gitee"]["errors"]),
                    msg=str(res["platforms"]["gitee"]["errors"]),
                )

    def test_blocks_manifest_case_collision_and_duplicate_entries(self) -> None:
        h1 = "1" * 64
        h2 = "2" * 64
        ver = self.VERSION
        # 1. 同清单大小写冲突
        text = (
            f"{h1}  LyricIsland-{ver}-Portable.zip\n"
            f"{h2}  lyricisland-{ver}-portable.zip\n"
        )
        entries, invalid = e2e_cpp_release.parse_sha256_manifest_text_strict(text)
        self.assertEqual(len(entries), 1)
        self.assertEqual(len(invalid), 1)
        self.assertIn("大小写冲突", invalid[0])

        # 2. Release API 返回重复/大小写冲突附件名
        with tempfile.TemporaryDirectory(prefix="e2e-redteam-dup-") as tmp:
            assets_dir = Path(tmp) / "public-release"
            create_complete_release_assets(assets_dir, ver)
            orig_zip = (assets_dir / f"LyricIsland-{ver}-Portable.zip").read_bytes()
            with _MockMirrorHTTPServer(routes={}) as srv:
                srv.routes.update(
                    E2eCppReleasePublicMirrorsTests()._build_routes_for_assets(
                        assets_dir,
                        srv.base_url,
                        mirror_names=[
                            f"LyricIsland-{ver}-Portable.zip",
                            f"lyricisland-{ver}-portable.zip",
                            f"LyricIsland-{ver}-SHA256.txt",
                        ],
                        override_bytes={
                            f"/gitcode/download/lyricisland-{ver}-portable.zip": orig_zip,
                            f"/gitee/download/lyricisland-{ver}-portable.zip": orig_zip,
                        },
                    )
                )
                res = e2e_cpp_release.check_public_mirrors(
                    REPO_ROOT,
                    None,
                    ver,
                    ["gitee"],
                    api_base_overrides={"gitee": f"{srv.base_url}/gitee/releases/tags/{{tag}}"},
                )
                self.assertFalse(res["ok"])
                self.assertTrue(
                    any("重复或大小写冲突" in e for e in res["platforms"]["gitee"]["errors"]),
                    msg=str(res["platforms"]["gitee"]["errors"]),
                )

    def test_blocks_forged_content_length_and_truncated_stream(self) -> None:
        ver = self.VERSION
        with tempfile.TemporaryDirectory(prefix="e2e-redteam-cl-") as tmp:
            assets_dir = Path(tmp) / "public-release"
            create_complete_release_assets(assets_dir, ver)
            orig_zip = (assets_dir / f"LyricIsland-{ver}-Portable.zip").read_bytes()

            # 1. 声称 Content-Length 比实际流大（模拟连接半途截断）
            with _MockMirrorHTTPServer(routes={}) as srv:
                srv.routes.update(
                    E2eCppReleasePublicMirrorsTests()._build_routes_for_assets(
                        assets_dir,
                        srv.base_url,
                        override_headers={
                            f"/gitee/download/LyricIsland-{ver}-Portable.zip": {
                                "Content-Length": str(len(orig_zip) + 4096),
                                "Connection": "close",
                            }
                        },
                    )
                )
                res = e2e_cpp_release.check_public_mirrors(
                    REPO_ROOT,
                    assets_dir,
                    ver,
                    ["gitee"],
                    api_base_overrides={"gitee": f"{srv.base_url}/gitee/releases/tags/{{tag}}"},
                )
                self.assertFalse(res["ok"])
                self.assertFalse(res["platforms"]["gitee"]["ok"])

            # 2. 非法非数字 Content-Length 响应头必须 fail-closed（不可静默跳过）
            with _MockMirrorHTTPServer(routes={}) as srv:
                srv.routes.update(
                    E2eCppReleasePublicMirrorsTests()._build_routes_for_assets(
                        assets_dir,
                        srv.base_url,
                        override_headers={
                            f"/gitee/download/LyricIsland-{ver}-Portable.zip": {
                                "Content-Length": "not-a-number",
                                "Connection": "close",
                            }
                        },
                    )
                )
                res_bad_cl = e2e_cpp_release.check_public_mirrors(
                    REPO_ROOT,
                    assets_dir,
                    ver,
                    ["gitee"],
                    api_base_overrides={"gitee": f"{srv.base_url}/gitee/releases/tags/{{tag}}"},
                )
                self.assertFalse(res_bad_cl["ok"])
                self.assertFalse(res_bad_cl["platforms"]["gitee"]["ok"])

    def test_blocks_html_landing_page_and_wrong_magic_impersonating_binary(self) -> None:
        ver = self.VERSION
        html_page = b"<!DOCTYPE html><html><head><title>Login</title></head><body>Anti-hotlink</body></html>"
        html_sha = hashlib.sha256(html_page).hexdigest().lower()
        forged_manifest = f"{html_sha}  LyricIsland-{ver}-Portable.zip\n".encode()

        with tempfile.TemporaryDirectory(prefix="e2e-redteam-html-") as tmp:
            assets_dir = Path(tmp) / "public-release"
            create_complete_release_assets(assets_dir, ver)

            # 1. HTTP 200 HTML 落地页冒充 ZIP（即便远端清单也被同步伪造为 HTML 哈希，无本地 assets 时仍必须拦截）
            with _MockMirrorHTTPServer(routes={}) as srv:
                srv.routes.update(
                    E2eCppReleasePublicMirrorsTests()._build_routes_for_assets(
                        assets_dir,
                        srv.base_url,
                        override_bytes={
                            f"/gitee/download/LyricIsland-{ver}-Portable.zip": html_page,
                            f"/gitee/download/LyricIsland-{ver}-SHA256.txt": forged_manifest,
                        },
                        override_headers={
                            f"/gitee/download/LyricIsland-{ver}-Portable.zip": {
                                "Content-Type": "text/html; charset=utf-8",
                            }
                        },
                    )
                )
                res_html = e2e_cpp_release.check_public_mirrors(
                    REPO_ROOT,
                    None,
                    ver,
                    ["gitee"],
                    api_base_overrides={"gitee": f"{srv.base_url}/gitee/releases/tags/{{tag}}"},
                )
                self.assertFalse(res_html["ok"])
                self.assertTrue(
                    any("HTML" in e for e in res_html["platforms"]["gitee"]["errors"]),
                    msg=str(res_html["platforms"]["gitee"]["errors"]),
                )

            # 2. 非 HTML 但魔数错误的二进制冒充 ZIP/EXE（application/octet-stream + 伪造清单哈希）
            bogus_bin = b"NOT-A-REAL-ZIP-OR-EXE-PAYLOAD-1234567890"
            bogus_sha = hashlib.sha256(bogus_bin).hexdigest().lower()
            forged_bogus_mf = f"{bogus_sha}  LyricIsland-{ver}-Portable.zip\n".encode()
            with _MockMirrorHTTPServer(routes={}) as srv:
                srv.routes.update(
                    E2eCppReleasePublicMirrorsTests()._build_routes_for_assets(
                        assets_dir,
                        srv.base_url,
                        override_bytes={
                            f"/gitee/download/LyricIsland-{ver}-Portable.zip": bogus_bin,
                            f"/gitee/download/LyricIsland-{ver}-SHA256.txt": forged_bogus_mf,
                        },
                    )
                )
                res_magic = e2e_cpp_release.check_public_mirrors(
                    REPO_ROOT,
                    None,
                    ver,
                    ["gitee"],
                    api_base_overrides={"gitee": f"{srv.base_url}/gitee/releases/tags/{{tag}}"},
                )
                self.assertFalse(res_magic["ok"])
                self.assertTrue(
                    any("魔数头无效" in e for e in res_magic["platforms"]["gitee"]["errors"]),
                    msg=str(res_magic["platforms"]["gitee"]["errors"]),
                )

    def test_robustness_mixed_crlf_and_invalid_utf8_in_manifest(self) -> None:
        h = "a" * 64
        # 混合 CRLF / LF 合法清单应正常解析
        entries, invalid = e2e_cpp_release.parse_sha256_manifest_text_strict(
            f"{h}  DotIsle-5.6.4-Setup.exe\r\n{h}  LyricIsland-5.6.4-Portable.zip\n"
        )
        self.assertEqual(invalid, [])
        self.assertEqual(len(entries), 2)

        # 非法 UTF-8 字节序列通过 replace 解码不崩溃且被判为非法校验行
        corrupt_text = b"\xff\xfe\x80 invalid-line\r\n".decode("utf-8", errors="replace")
        entries_bad, invalid_bad = e2e_cpp_release.parse_sha256_manifest_text_strict(corrupt_text)
        self.assertEqual(entries_bad, {})
        self.assertEqual(len(invalid_bad), 1)

    def test_blocks_non_http_url_schemes_and_oversized_manifest_payload(self) -> None:
        ver = self.VERSION
        with tempfile.TemporaryDirectory(prefix="e2e-redteam-scheme-cap-") as tmp:
            tmp_dir = Path(tmp)
            assets_dir = tmp_dir / "public-release"
            create_complete_release_assets(assets_dir, ver)

            # 1. fetch_json 拒绝 file:// 本地文件协议
            local_release_json = tmp_dir / "release.json"
            local_release_json.write_text(json.dumps({"assets": []}), encoding="utf-8")
            res_file_api = e2e_cpp_release.check_public_mirrors(
                REPO_ROOT,
                assets_dir,
                ver,
                ["gitee"],
                api_base_overrides={"gitee": local_release_json.as_uri()},
            )
            self.assertFalse(res_file_api["ok"])
            self.assertTrue(
                any("HTTP/HTTPS" in e for e in res_file_api["platforms"]["gitee"]["errors"]),
                msg=str(res_file_api["platforms"]["gitee"]["errors"]),
            )

            # 2. fetch_stream_sha256 拒绝 browser_download_url 中的 file:// 协议（清单与二进制均拒绝）
            manifest_uri = (assets_dir / f"LyricIsland-{ver}-SHA256.txt").as_uri()
            zip_uri = (assets_dir / f"LyricIsland-{ver}-Portable.zip").as_uri()
            file_scheme_release = json.dumps(
                {
                    "assets": [
                        {"name": f"LyricIsland-{ver}-SHA256.txt", "browser_download_url": manifest_uri},
                        {"name": f"LyricIsland-{ver}-Portable.zip", "browser_download_url": zip_uri},
                    ]
                }
            ).encode("utf-8")
            with _MockMirrorHTTPServer(
                routes={f"/gitee/releases/tags/v{ver}": (200, file_scheme_release, {"Content-Type": "application/json"})}
            ) as srv:
                res_file_dl = e2e_cpp_release.check_public_mirrors(
                    REPO_ROOT,
                    assets_dir,
                    ver,
                    ["gitee"],
                    api_base_overrides={"gitee": f"{srv.base_url}/gitee/releases/tags/{{tag}}"},
                )
                self.assertFalse(res_file_dl["ok"])
                errors_dl = res_file_dl["platforms"]["gitee"]["errors"]
                self.assertGreaterEqual(
                    sum(1 for e in errors_dl if "HTTP/HTTPS" in e),
                    2,
                    msg=str(errors_dl),
                )

            # 3. capture_bytes=True 清单下载超过 MAX_MANIFEST_CAPTURE_BYTES 上限时必须中断拒绝
            oversized_manifest = b"a" * (e2e_cpp_release.MAX_MANIFEST_CAPTURE_BYTES + 1024)
            with _MockMirrorHTTPServer(routes={}) as srv:
                srv.routes.update(
                    E2eCppReleasePublicMirrorsTests()._build_routes_for_assets(
                        assets_dir,
                        srv.base_url,
                        override_bytes={
                            f"/gitee/download/LyricIsland-{ver}-SHA256.txt": oversized_manifest,
                        },
                    )
                )
                res_oversize = e2e_cpp_release.check_public_mirrors(
                    REPO_ROOT,
                    assets_dir,
                    ver,
                    ["gitee"],
                    api_base_overrides={"gitee": f"{srv.base_url}/gitee/releases/tags/{{tag}}"},
                )
                self.assertFalse(res_oversize["ok"])
                self.assertTrue(
                    any("超过上限" in e for e in res_oversize["platforms"]["gitee"]["errors"]),
                    msg=str(res_oversize["platforms"]["gitee"]["errors"]),
                )

            # 4. 无 Content-Length 流式传输超限时同样必须中断拒绝
            with _MockMirrorHTTPServer(routes={}) as srv:
                srv.routes.update(
                    E2eCppReleasePublicMirrorsTests()._build_routes_for_assets(
                        assets_dir,
                        srv.base_url,
                        override_bytes={
                            f"/gitee/download/LyricIsland-{ver}-SHA256.txt": oversized_manifest,
                        },
                        override_headers={
                            f"/gitee/download/LyricIsland-{ver}-SHA256.txt": {
                                "Content-Length": "",
                                "Connection": "close",
                            }
                        },
                    )
                )
                res_stream_oversize = e2e_cpp_release.check_public_mirrors(
                    REPO_ROOT,
                    assets_dir,
                    ver,
                    ["gitee"],
                    api_base_overrides={"gitee": f"{srv.base_url}/gitee/releases/tags/{{tag}}"},
                )
                self.assertFalse(res_stream_oversize["ok"])
                self.assertTrue(
                    any("超过上限" in e for e in res_stream_oversize["platforms"]["gitee"]["errors"]),
                    msg=str(res_stream_oversize["platforms"]["gitee"]["errors"]),
                )


if __name__ == "__main__":
    unittest.main()
