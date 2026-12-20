import hashlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

REPO_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO_ROOT / "build"))
import e2e_cpp_release as e2e  # noqa: E402
import sign_manifest as sm  # noqa: E402


def _make_pinned_header(path: Path, entries: list[tuple[str, str | None]]) -> Path:
    parts = []
    for key_id, xy_hex in entries:
        if xy_hex is None:
            parts.append(f'    {{"{key_id}", {{}}}},')
        else:
            byte_list = ", ".join(f"0x{b:02x}" for b in bytes.fromhex(xy_hex))
            parts.append(f'    {{"{key_id}", {{{byte_list}}}}},')
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(
        "inline constexpr std::array<PinnedPublicKey, 2> kPinnedManifestKeys{{\n" + "\n".join(parts) + "\n}};\n",
        encoding="utf-8",
    )
    return path


class _FakeResponse:
    def __init__(self, payload: bytes):
        self._buf = io.BytesIO(payload)

    def read(self, n: int = -1) -> bytes:
        return self._buf.read(n)

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc, tb):
        return False


class CheckAssetsGateTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.version = "5.6.3"
        self.assets = self.root / "assets"
        self.assets.mkdir()
        self.priv_pem, _, self.pub_hex = sm.generate_keypair_pem()
        self.other_priv, _, _ = sm.generate_keypair_pem()
        self.header = _make_pinned_header(
            self.root / "Cpp" / "island-core" / "src" / "updater_security.h",
            [("dotisle-ota-2026-primary", self.pub_hex), ("dotisle-ota-2026-next", None)],
        )

        # Create dummy release payload referenced by manifests
        self.archive = self.assets / f"DotIsle-{self.version}-Portable.7z"
        self.archive.write_bytes(b"dotisle-archive")
        digest = hashlib.sha256(self.archive.read_bytes()).hexdigest()
        manifest_line = f"{digest}  {self.archive.name}\n"

        for name in (f"DotIsle-{self.version}-SHA256.txt", f"LyricIsland-{self.version}-SHA256.txt"):
            mf = self.assets / name
            mf.write_text(manifest_line, encoding="ascii")
            sig = self.assets / f"{name}.sig"
            sig.write_text(sm.sign_manifest_bytes(mf.read_bytes(), self.priv_pem), encoding="ascii")

    def test_strict_mode_passes_with_pinned_key_signatures(self):
        res = e2e.check_assets_gate(self.assets, self.version, repo=self.root)
        self.assertTrue(res["ok"], res)
        self.assertEqual(len(res["signatures"]), 2)
        for info in res["signatures"].values():
            self.assertTrue(info["ok"])
            self.assertEqual(info["matched_pinned_key"], "dotisle-ota-2026-primary")

    def test_fails_when_manifest_or_sig_is_missing(self):
        (self.assets / f"DotIsle-{self.version}-SHA256.txt.sig").unlink()
        res = e2e.check_assets_gate(self.assets, self.version, repo=self.root)
        self.assertFalse(res["ok"])
        self.assertTrue(any("缺少必需的清单签名文件" in e for e in res["errors"]))

        (self.assets / f"LyricIsland-{self.version}-SHA256.txt").unlink()
        res2 = e2e.check_assets_gate(self.assets, self.version, repo=self.root)
        self.assertFalse(res2["ok"])
        self.assertTrue(any("缺少必需的 SHA-256 清单文件" in e for e in res2["errors"]))

    def test_rejects_ephemeral_by_default_and_allows_with_flag(self):
        for name in (f"DotIsle-{self.version}-SHA256.txt", f"LyricIsland-{self.version}-SHA256.txt"):
            mf = self.assets / name
            sig = self.assets / f"{name}.sig"
            sig.write_text(
                sm.sign_manifest_bytes(mf.read_bytes(), self.other_priv, key_id=sm.EPHEMERAL_KEY_ID),
                encoding="ascii",
            )

        strict_res = e2e.check_assets_gate(self.assets, self.version, repo=self.root)
        self.assertFalse(strict_res["ok"])
        self.assertTrue(any(sm.EPHEMERAL_KEY_ID in e for e in strict_res["errors"]))

        relaxed_res = e2e.check_assets_gate(self.assets, self.version, repo=self.root, allow_ephemeral_sig=True)
        self.assertTrue(relaxed_res["ok"], relaxed_res)

    def test_rejects_wrong_key_and_tampered_manifest(self):
        mf = self.assets / f"LyricIsland-{self.version}-SHA256.txt"
        sig = self.assets / f"LyricIsland-{self.version}-SHA256.txt.sig"
        sig.write_text(sm.sign_manifest_bytes(mf.read_bytes(), self.other_priv), encoding="ascii")

        res = e2e.check_assets_gate(self.assets, self.version, repo=self.root)
        self.assertFalse(res["ok"])
        self.assertTrue(any("签名校验失败" in e for e in res["errors"]))


class CheckPublicMirrorsTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.version = "5.6.3"
        self.priv_pem, _, self.pub_hex = sm.generate_keypair_pem()
        self.other_priv, _, _ = sm.generate_keypair_pem()

        _make_pinned_header(
            self.root / "Cpp" / "island-core" / "src" / "updater_security.h",
            [("dotisle-ota-2026-primary", self.pub_hex), ("dotisle-ota-2026-next", None)],
        )
        sources_path = self.root / "Assets" / "UpdateSources.json"
        sources_path.parent.mkdir(parents=True, exist_ok=True)
        sources_path.write_text(
            json.dumps(
                {
                    "githubRepository": "https://github.com/Heiamer/DotIsle",
                    "gitcodeRepository": "https://gitcode.com/Heiamer/Dotisle",
                    "giteeRepository": "https://gitee.com/heiamer/abc",
                }
            ),
            encoding="utf-8",
        )

        self.assets = self.root / "assets"
        self.assets.mkdir()
        self.manifest_name = f"LyricIsland-{self.version}-SHA256.txt"
        self.sig_name = f"{self.manifest_name}.sig"
        self.manifest_bytes = (
            "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef  LyricIsland-5.6.3-Portable.zip\n"
        ).encode("ascii")
        self.sig_bytes = sm.sign_manifest_bytes(self.manifest_bytes, self.priv_pem).encode("ascii")
        (self.assets / self.manifest_name).write_bytes(self.manifest_bytes)
        (self.assets / self.sig_name).write_bytes(self.sig_bytes)

    def test_gitcode_uses_host_from_update_sources_and_verifies_pinned_sig(self):
        seen_urls: list[str] = []
        gitcode_api = f"https://gitcode.com/api/v5/repos/Heiamer/Dotisle/releases/tags/v{self.version}"
        manifest_url = "https://gitcode.com/dl/manifest.txt"
        sig_url = "https://gitcode.com/dl/manifest.txt.sig"

        def fake_urlopen(req, timeout=20):
            url = req.full_url if hasattr(req, "full_url") else str(req)
            seen_urls.append(url)
            if url == gitcode_api:
                payload = {
                    "assets": [
                        {"name": self.manifest_name, "browser_download_url": manifest_url},
                        {"name": self.sig_name, "browser_download_url": sig_url},
                    ]
                }
                return _FakeResponse(json.dumps(payload).encode("utf-8"))
            if url == manifest_url:
                return _FakeResponse(self.manifest_bytes)
            if url == sig_url:
                return _FakeResponse(self.sig_bytes)
            raise AssertionError(f"Unexpected URL requested: {url}")

        with mock.patch.object(e2e.urllib.request, "urlopen", side_effect=fake_urlopen):
            res = e2e.check_public_mirrors(self.root, self.assets, self.version, ["gitcode"])

        self.assertTrue(res["ok"], res)
        self.assertIn(gitcode_api, seen_urls)
        self.assertFalse(any("api.gitcode.com" in u for u in seen_urls))
        self.assertTrue(res["platforms"]["gitcode"]["checked_assets"][self.manifest_name])
        self.assertTrue(res["platforms"]["gitcode"]["checked_assets"][self.sig_name])
        self.assertEqual(
            res["platforms"]["gitcode"]["verified_signatures"][self.sig_name]["matched_pinned_key"],
            "dotisle-ota-2026-primary",
        )

    def test_fails_on_empty_remote_assets(self):
        def fake_urlopen(req, timeout=20):
            return _FakeResponse(json.dumps({"assets": []}).encode("utf-8"))

        with mock.patch.object(e2e.urllib.request, "urlopen", side_effect=fake_urlopen):
            res = e2e.check_public_mirrors(self.root, self.assets, self.version, ["gitee"])

        self.assertFalse(res["ok"])
        self.assertTrue(any("附件列表为空" in e for e in res["platforms"]["gitee"]["errors"]))

    def test_fails_when_mirror_sig_is_missing_or_wrong_key(self):
        manifest_url = "https://gitee.com/dl/manifest.txt"
        sig_url = "https://gitee.com/dl/manifest.txt.sig"

        # Case 1: missing .sig
        def fake_missing_sig(req, timeout=20):
            url = req.full_url
            if url.endswith(f"/tags/v{self.version}"):
                return _FakeResponse(
                    json.dumps({"assets": [{"name": self.manifest_name, "browser_download_url": manifest_url}]}).encode(
                        "utf-8"
                    )
                )
            if url == manifest_url:
                return _FakeResponse(self.manifest_bytes)
            raise AssertionError(f"Unexpected URL: {url}")

        with mock.patch.object(e2e.urllib.request, "urlopen", side_effect=fake_missing_sig):
            res_missing = e2e.check_public_mirrors(self.root, self.assets, self.version, ["gitee"])
        self.assertFalse(res_missing["ok"])
        self.assertTrue(any("缺少" in e for e in res_missing["platforms"]["gitee"]["errors"]))

        # Case 2: wrong signing key
        bad_sig = sm.sign_manifest_bytes(self.manifest_bytes, self.other_priv).encode("ascii")

        def fake_wrong_key(req, timeout=20):
            url = req.full_url
            if url.endswith(f"/tags/v{self.version}"):
                return _FakeResponse(
                    json.dumps(
                        {
                            "assets": [
                                {"name": self.manifest_name, "browser_download_url": manifest_url},
                                {"name": self.sig_name, "browser_download_url": sig_url},
                            ]
                        }
                    ).encode("utf-8")
                )
            if url == manifest_url:
                return _FakeResponse(self.manifest_bytes)
            if url == sig_url:
                return _FakeResponse(bad_sig)
            raise AssertionError(f"Unexpected URL: {url}")

        with mock.patch.object(e2e.urllib.request, "urlopen", side_effect=fake_wrong_key):
            res_bad = e2e.check_public_mirrors(self.root, None, self.version, ["gitee"])
        self.assertFalse(res_bad["ok"])
        self.assertTrue(any("签名校验失败" in e for e in res_bad["platforms"]["gitee"]["errors"]))


class CheckCenterProbesTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def _make_fake_center(self, script_body: str) -> Path:
        script = self.root / "fake_center.py"
        script.write_text("#!/usr/bin/env python3\n" + script_body, encoding="utf-8")
        script.chmod(0o755)
        return script

    def test_lyrics_worker_probe_passes_on_valid_json_rpc(self):
        fake = self._make_fake_center(
            "import json, sys\n"
            "assert sys.argv[1:] == ['--lyrics-worker']\n"
            "for line in sys.stdin:\n"
            "    req = json.loads(line)\n"
            "    if req['Op'] == 'ping':\n"
            "        print(json.dumps({'ID': req['ID']}), flush=True)\n"
            "    elif req['Op'] == 'taskbar-plan':\n"
            "        print(json.dumps({'ID': req['ID'], 'Hits': [{'Title': req['Title']}]}), flush=True)\n"
        )
        res = e2e.check_center_lyrics_worker(fake)
        self.assertTrue(res["ok"], res)
        self.assertEqual(len(res["replies"]), 2)

    def test_lyrics_worker_probe_fails_on_error_or_empty_hits(self):
        fake = self._make_fake_center(
            "import json, sys\n"
            "for line in sys.stdin:\n"
            "    req = json.loads(line)\n"
            "    print(json.dumps({'ID': req['ID'], 'Error': 'boom'}), flush=True)\n"
        )
        res = e2e.check_center_lyrics_worker(fake)
        self.assertFalse(res["ok"])
        self.assertTrue(any("boom" in err for err in res["errors"]))

    def test_renderer_build_probe_checks_marker(self):
        ok_fake = self._make_fake_center("import sys\nprint('DOTISLE_HARDWARE_RENDERER=1')\n")
        self.assertTrue(e2e.check_center_renderer_build(ok_fake)["ok"])

        bad_fake = self._make_fake_center("import sys\nsys.exit(1)\n")
        self.assertFalse(e2e.check_center_renderer_build(bad_fake)["ok"])

    def test_e2e_service_cases_declare_mygo_center_coverage(self):
        src = (REPO_ROOT / "e2e" / "service_cases.py").read_text(encoding="utf-8")
        for needle in (
            "'center-lyrics-worker'",
            "'center-restored-features-ipc'",
            "--lyrics-worker",
            "--page=calendar-sync",
            "--page=config-backup",
            "aiSessionConfigure",
            "imAggregatorConfigure",
            "setCalendarConfig",
            "setMultiMonitorConfig",
            "setShelfConfig",
            "reloadSettings",
        ):
            self.assertIn(needle, src, f"Missing E2E coverage token: {needle}")


class CheckRuntimeGateAndResidualTests(unittest.TestCase):
    def _populate_valid_runtime(self, runtime: Path) -> None:
        runtime.mkdir(parents=True, exist_ok=True)
        for name in e2e.REQUIRED_BINARIES:
            (runtime / name).write_bytes(b"MZ-stub-" + name.encode("ascii"))
        for rel in e2e.REQUIRED_RUNTIME_PATHS:
            target = runtime / rel
            if rel == "licenses":
                target.mkdir(parents=True, exist_ok=True)
                (target / "README.txt").write_text("license\n", encoding="utf-8")
            else:
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_text("ok\n", encoding="utf-8")

    def test_runtime_gate_passes_with_five_binaries_and_rejects_native_center_residual(self):
        with tempfile.TemporaryDirectory() as tmp:
            runtime = Path(tmp) / "DotIsle-5.6.3"
            self._populate_valid_runtime(runtime)

            fake_proc = mock.Mock(returncode=0, stdout="", stderr="")
            with (
                mock.patch.object(e2e.subprocess, "run", return_value=fake_proc),
                mock.patch.object(e2e.os, "name", "posix"),
            ):
                res = e2e.check_runtime_gate(runtime)
            self.assertTrue(res["ok"], res)
            self.assertIn("LyricIsland.exe", res["binaries"])
            self.assertIn("LyricIsland.Center.exe", res["binaries"])
            self.assertNotIn("DotIsle.Center.Native.exe", res["binaries"])

            # Injecting deprecated DotIsle.Center.Native.exe must fail explicitly
            (runtime / "DotIsle.Center.Native.exe").write_bytes(b"forbidden")
            with (
                mock.patch.object(e2e.subprocess, "run", return_value=fake_proc),
                mock.patch.object(e2e.os, "name", "posix"),
            ):
                res_bad = e2e.check_runtime_gate(runtime)
            self.assertFalse(res_bad["ok"])
            self.assertTrue(any("DotIsle.Center.Native.exe" in err for err in res_bad["errors"]), res_bad)

    def test_live_smoke_three_states_and_forbids_native_center(self):
        with tempfile.TemporaryDirectory() as tmp:
            runtime = Path(tmp) / "DotIsle-5.6.3"
            self._populate_valid_runtime(runtime)

            fake_run = mock.Mock(returncode=0, stdout="", stderr="")
            pipe_calls: list[str] = []
            active_data_dir: list[Path] = []

            def fake_popen(args, *a, **kw):
                if "--data-dir" in args:
                    idx = args.index("--data-dir")
                    active_data_dir.append(Path(args[idx + 1]))
                return self._make_alive_proc()

            def fake_pipe(pipe_short, command, value=None, **kwargs):
                pipe_calls.append(command)
                if command == "state":
                    return {"success": True, "settings": {"SettingsTheme": "Light"}}
                if command == "update" and active_data_dir:
                    if pipe_short.endswith(".corrupted_config"):
                        return {"success": False, "message": "设置文件异常，原文件已保留"}
                    (active_data_dir[-1] / "settings.json").write_text(
                        json.dumps({value["key"]: value["value"]}), encoding="utf-8"
                    )
                return {"success": True}

            with (
                mock.patch.object(e2e, "_is_windows", return_value=True),
                mock.patch.object(e2e.time, "sleep", return_value=None),
                mock.patch.object(e2e.subprocess, "run", return_value=fake_run),
                mock.patch.object(e2e.subprocess, "Popen", side_effect=fake_popen),
                mock.patch.object(e2e, "_named_pipe_request", side_effect=fake_pipe),
                mock.patch.object(e2e, "check_center_renderer_build", return_value={"ok": True, "errors": []}),
                mock.patch.object(
                    e2e,
                    "check_center_lyrics_worker",
                    return_value={"ok": True, "exit_code": 0, "replies": [{}, {}], "errors": []},
                ),
                mock.patch.object(
                    e2e,
                    "_run_island_and_center_pipe_smoke",
                    return_value={"ok": True, "center_api_state_ok": True, "center_exit_code": 0, "errors": []},
                ),
            ):
                res = e2e.run_live_smoke(runtime)

            self.assertTrue(res["ok"], res)
            self.assertEqual(set(res["states"].keys()), {"fresh", "legacy_migration", "corrupted_config"})
            self.assertTrue(res["states"]["corrupted_config"]["corrupted_write_protected"])
            self.assertEqual(res["module_check_exit"], 0)
            self.assertEqual(res["center_lyrics_worker_exit"], 0)
            self.assertTrue(res["center_island_coproc"]["ok"])
            self.assertIn("state", pipe_calls)
            self.assertIn("update", pipe_calls)
            self.assertIn("prepareUpdateExit", pipe_calls)

            # Injecting deprecated DotIsle.Center.Native.exe must fail live smoke before launching
            (runtime / "DotIsle.Center.Native.exe").write_bytes(b"forbidden")
            with mock.patch.object(e2e, "_is_windows", return_value=True):
                res_bad = e2e.run_live_smoke(runtime)
            self.assertFalse(res_bad["ok"])
            self.assertTrue(any("DotIsle.Center.Native.exe" in err for err in res_bad["errors"]), res_bad)

    def test_corrupted_config_fails_if_update_overwrites_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            runtime = Path(tmp) / "DotIsle-5.6.3"
            self._populate_valid_runtime(runtime)
            active_data_dir: list[Path] = []

            def fake_popen(args, *a, **kw):
                if "--data-dir" in args:
                    active_data_dir.append(Path(args[args.index("--data-dir") + 1]))
                return self._make_alive_proc()

            def bad_pipe(pipe_short, command, value=None, **kwargs):
                if command == "update" and active_data_dir:
                    (active_data_dir[-1] / "settings.json").write_text('{"SettingsTheme":"Dark"}', encoding="utf-8")
                return {"success": True}

            with (
                mock.patch.object(e2e.time, "sleep", return_value=None),
                mock.patch.object(e2e.subprocess, "Popen", side_effect=fake_popen),
                mock.patch.object(e2e, "_named_pipe_request", side_effect=bad_pipe),
            ):
                st = e2e._run_island_state_smoke(
                    runtime, "corrupted_config", e2e.THREE_STATE_CONFIGS["corrupted_config"]
                )

            self.assertFalse(st["ok"])
            self.assertFalse(st["corrupted_write_protected"])
            self.assertTrue(any("应被拒绝保护原文件" in err for err in st["errors"]), st)
            self.assertTrue(any("未被原样保留" in err for err in st["errors"]), st)

    def test_main_outputs_chinese_report_safely_on_cp1252_stdout(self):
        import io

        # Case 1: reconfigurable cp1252 TextIOWrapper (mirrors Windows Python 3.12 default stdout)
        raw_buf = io.BytesIO()
        cp1252_stdout = io.TextIOWrapper(raw_buf, encoding="cp1252", errors="strict")
        fake_source = {"ok": False, "errors": ["本地化校验失败：包含中文字符测试"]}

        with (
            mock.patch.object(e2e.sys, "argv", ["e2e_cpp_release.py", "--repo", str(REPO_ROOT), "--version", "5.6.3"]),
            mock.patch.object(e2e.sys, "stdout", cp1252_stdout),
            mock.patch.object(e2e, "check_source_gate", return_value=fake_source),
        ):
            rc = e2e.main()

        cp1252_stdout.flush()
        output_text = raw_buf.getvalue().decode("utf-8")
        self.assertEqual(rc, 1)
        parsed = json.loads(output_text)
        self.assertEqual(parsed["gates"]["source"]["errors"], fake_source["errors"])

        # Case 2: non-reconfigurable strict cp1252 stream falls back to ensure_ascii=True without raising
        class _StrictCp1252Stream:
            def __init__(self):
                self.chunks: list[str] = []

            def write(self, text: str) -> int:
                text.encode("cp1252", errors="strict")
                self.chunks.append(text)
                return len(text)

            def flush(self) -> None:
                pass

        strict_stream = _StrictCp1252Stream()
        with mock.patch.object(e2e.sys, "stdout", strict_stream):
            e2e._print_json_report({"ok": False, "errors": ["中文错误回退测试"]})
        parsed_fallback = json.loads("".join(strict_stream.chunks))
        self.assertEqual(parsed_fallback["errors"], ["中文错误回退测试"])

    @staticmethod
    def _make_alive_proc():
        proc = mock.Mock()
        proc.pid = 4242
        proc.returncode = None
        state = {"terminated": False}

        def poll():
            return 0 if state["terminated"] else None

        def terminate():
            state["terminated"] = True
            proc.returncode = 0

        proc.poll.side_effect = poll
        proc.terminate.side_effect = terminate
        proc.wait.return_value = 0
        return proc


if __name__ == "__main__":
    unittest.main()
