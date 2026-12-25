"""tools/verification_contract.py 单元测试（验证单一权威契约与零漂移）。"""

from __future__ import annotations

import os
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
TOOLS_DIR = REPO_ROOT / "tools"
BUILD_DIR = REPO_ROOT / "build"
TESTS_DIR = REPO_ROOT / "tests"
for _dir in (TOOLS_DIR, BUILD_DIR, TESTS_DIR):
    if str(_dir) not in sys.path:
        sys.path.insert(0, str(_dir))

import e2e_cpp_release
import pr_gate
import qa_full_e2e_gate
import verification_contract as vc


def _create_complete_runtime(root: Path, contract: vc.VerificationContract) -> None:
    root.mkdir(parents=True, exist_ok=True)
    for binary in contract.required_binaries:
        (root / binary).write_bytes(b"MZ-stub-" + binary.encode("ascii"))
    for rel in contract.required_runtime_paths:
        target = root / rel
        if rel in {"Assets/Sounds", "Assets/TransportIcons", "Assets/DeviceIcons", "licenses"}:
            target.mkdir(parents=True, exist_ok=True)
        else:
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(b"fixture")
    (root / "Assets" / "Sounds" / "notify.wav").write_bytes(b"RIFF-wav")
    (root / "licenses" / "MIT.txt").write_bytes(b"MIT")


class VerificationContractTests(unittest.TestCase):
    def test_contract_is_shared_without_drift_across_all_gates(self) -> None:
        contract = vc.load_verification_contract()

        self.assertEqual(pr_gate.CRYSTAL_SHADER_PATH, contract.crystal_shader_path)
        self.assertEqual(pr_gate.CRYSTAL_SHADER_SHA256, contract.crystal_shader_sha256)

        self.assertEqual(e2e_cpp_release.CRYSTAL_HLSL_SHA256, contract.crystal_shader_sha256)
        self.assertEqual(qa_full_e2e_gate.CRYSTAL_HLSL_SHA256, contract.crystal_shader_sha256)

        self.assertEqual(e2e_cpp_release.REQUIRED_BINARIES, set(contract.required_binaries))
        self.assertEqual(qa_full_e2e_gate.REQUIRED_BINARIES, set(contract.required_binaries))

        self.assertEqual(e2e_cpp_release.FORBIDDEN_BINARIES, set(contract.forbidden_binaries))
        self.assertEqual(qa_full_e2e_gate.FORBIDDEN_BINARIES, set(contract.forbidden_binaries))
        self.assertIn("dotisle.center.native.exe", e2e_cpp_release.FORBIDDEN_BINARIES)

        self.assertEqual(e2e_cpp_release.REQUIRED_DESKTOP_EXPORTS, list(contract.required_desktop_exports))
        self.assertEqual(qa_full_e2e_gate.REQUIRED_DESKTOP_EXPORTS, list(contract.required_desktop_exports))

        self.assertEqual(e2e_cpp_release.REQUIRED_RUNTIME_PATHS, list(contract.required_runtime_paths))
        self.assertEqual(qa_full_e2e_gate.REQUIRED_RUNTIME_PATHS, list(contract.required_runtime_paths))
        self.assertEqual(len(contract.required_runtime_paths), 16)

    def test_no_hardcoded_crystal_sha256_in_gates_or_ci_workflows(self) -> None:
        contract = vc.load_verification_contract()
        expected_hash = contract.crystal_shader_sha256
        consumers = [
            REPO_ROOT / "tools" / "pr_gate.py",
            REPO_ROOT / "build" / "e2e_cpp_release.py",
            REPO_ROOT / "tests" / "qa_full_e2e_gate.py",
            REPO_ROOT / ".github" / "workflows" / "ci.yml",
            REPO_ROOT / "tools" / "ci-templates" / "ci.yml",
            REPO_ROOT / ".github" / "workflows" / "windows-cpp-release.yml",
        ]
        for path in consumers:
            with self.subTest(file=str(path.relative_to(REPO_ROOT))):
                text = path.read_text(encoding="utf-8")
                self.assertNotIn(expected_hash, text.upper())
                self.assertIn("verification_contract", text)

    def test_verify_crystal_shader_positive_and_tampered_negative(self) -> None:
        ok_res = vc.verify_crystal_shader(REPO_ROOT)
        self.assertTrue(ok_res["ok"], msg=str(ok_res))
        self.assertEqual(vc.main(["verify-shader", "--repo", str(REPO_ROOT)]), 0)

        with tempfile.TemporaryDirectory(prefix="vc-shader-tamper-") as tmp:
            fake_repo = Path(tmp)
            shader = fake_repo / "Cpp" / "island-core" / "shaders" / "crystal.hlsl"
            shader.parent.mkdir(parents=True)
            shader.write_text("// tampered\n", encoding="utf-8")
            bad_res = vc.verify_crystal_shader(fake_repo)
            self.assertFalse(bad_res["ok"])
            self.assertEqual(vc.main(["verify-shader", "--repo", str(fake_repo)]), 1)

    def test_verify_runtime_layout_catches_previously_drifted_binary_and_assets(self) -> None:
        contract = vc.load_verification_contract()
        with tempfile.TemporaryDirectory(prefix="vc-runtime-") as tmp:
            runtime = Path(tmp) / "DotIsle-5.6.4"
            _create_complete_runtime(runtime, contract)
            self.assertTrue(vc.verify_runtime_layout(runtime, contract)["ok"])

            # 1 个曾漂移的禁用二进制：dotisle.center.native.exe
            (runtime / "dotisle.center.native.exe").write_bytes(b"legacy")
            bad_bin = vc.verify_runtime_layout(runtime, contract)
            self.assertFalse(bad_bin["ok"])
            self.assertTrue(any("dotisle.center.native.exe" in e for e in bad_bin["errors"]))
            (runtime / "dotisle.center.native.exe").unlink()

            # 曾漂移的必需运行时资源：Assets/DemoCover.png 与 Assets/Fonts/NotoSansJP.ttf
            for drifted in ("Assets/DemoCover.png", "Assets/Fonts/NotoSansJP.ttf"):
                target = runtime / drifted
                saved = target.read_bytes()
                target.unlink()
                bad_asset = vc.verify_runtime_layout(runtime, contract)
                self.assertFalse(bad_asset["ok"])
                self.assertTrue(any(drifted in e for e in bad_asset["errors"]))
                target.write_bytes(saved)

    def test_e2e_cpp_release_live_smoke_does_not_silently_skip_on_non_windows(self) -> None:
        if os.name == "nt":
            return
        res = e2e_cpp_release.run_live_smoke(REPO_ROOT)
        self.assertFalse(res["ok"])
        self.assertNotIn("skipped", res)
        self.assertTrue(any("拒绝静默跳过" in e for e in res["errors"]))


if __name__ == "__main__":
    unittest.main()
