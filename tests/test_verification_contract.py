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

    def test_verify_version_consistency_passes_on_repo_and_detects_drift(self) -> None:
        # 1. 当前仓库主干默认模式与 --check-workflows 必须通过（全栈与 CMakeLists.txt 单一真相源一致）
        expected_version = vc.resolve_source_version(REPO_ROOT)
        res = vc.verify_version_consistency(REPO_ROOT, check_workflows=True)
        self.assertTrue(res["ok"], msg=str(res["errors"]))
        self.assertEqual(res["source_version"], expected_version)
        self.assertEqual(vc.main(["verify-versions", "--repo", str(REPO_ROOT), "--check-workflows"]), 0)

        # 2. 构造隔离临时仓库验证：非 6.0.0 主次版本（6.1.0）升级时 Common-Controls 固定 6.0.0.0 通过，
        # 且各类漂移与 --check-workflows 开关均可被精确检出
        with tempfile.TemporaryDirectory(prefix="vc-versions-") as tmp:
            fake = Path(tmp)
            files = {
                "Cpp/island-core/CMakeLists.txt": (
                    "project(island_core VERSION 6.1.0 LANGUAGES CXX)\n"
                    "install(FILES ../../release-notes/DotIsle-6.1.0-Notes.md DESTINATION . RENAME ReleaseNotes.md)\n"
                ),
                "Cpp/island-core/Portable.json": '{"portable":true,"version":"6.1.0","channel":"native-preview"}\n',
                "Cpp/island-core/src/clean.cpp": (
                    '#include "dotisle_version.h"\n'
                    'constexpr const char* kVer = DOTISLE_VERSION_STR;\n'
                ),
                "Cpp/island-core/src/clean_widgets.inl": (
                    '#include "dotisle_version.h"\n'
                    'constexpr const char* kWidgetVer = DOTISLE_VERSION_STR;\n'
                ),
                "release-notes/DotIsle-6.1.0-Notes.md": "# 6.1.0\n",
                "Go/settings-center/resources.rc": (
                    'FILEVERSION 6,1,0,0\nPRODUCTVERSION 6,1,0,0\n'
                    'VALUE "FileVersion", "6.1.0\\0"\nVALUE "ProductVersion", "6.1.0\\0"\n'
                ),
                "Go/settings-center/app.manifest": (
                    '<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">'
                    "<dependency><dependentAssembly>"
                    "<assemblyIdentity type='win32' name='Microsoft.Windows.Common-Controls' "
                    "version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' />"
                    "</dependentAssembly></dependency></assembly>\n"
                ),
                "Go/settings-center/consent/consent_windows.go": 'package consent\nfunc v() string { return "6.1.0" }\n',
                "Go/settings-center/diagnostics/bundle.go": 'package diagnostics\nfunc b() { ver = "6.1.0" }\n',
                "Go/settings-center/prefs/backup_migration.go": 'package prefs\nconst MigrationAppVersion = "6.1.0"\n',
                "build/installer_cpp.iss": '#define AppVersion "6.1.0"\n',
                "sdk/python/pyproject.toml": '[project]\nversion = "6.1.0"\n',
                "sdk/python/dotisle/__init__.py": '__version__ = "6.1.0"\n',
                "sdk/python/README.md": "# DotIsle Python SDK (6.1.0)\n",
                "sdk/powershell/DotIsle/DotIsle.psd1": "@{\n    ModuleVersion = '6.1.0'\n}\n",
                "sdk/powershell/DotIsle/DotIsle.psm1": "$script:DotIsleVersion = '6.1.0'\n",
                "sdk/powershell/README.md": "# DotIsle PowerShell SDK (6.1.0)\n",
                "README.md": "python build/e2e_cpp_release.py --repo . --version 6.1.0 --runtime out\n",
                "README_EN.md": "python build/e2e_cpp_release.py --repo . --version 6.1.0 --runtime out\n",
                "AGENTS.md": "$ver = '6.1.0'\n",
                "packaging/scoop/dotisle.json": '{"version": "6.1.0"}\n',
                "packaging/winget/manifests/h/Heiamer/DotIsle/6.1.0/Heiamer.DotIsle.yaml": "PackageVersion: 6.1.0\n",
                "packaging/winget/manifests/h/Heiamer/DotIsle/6.1.0/Heiamer.DotIsle.installer.yaml": "PackageVersion: 6.1.0\n",
                "packaging/winget/manifests/h/Heiamer/DotIsle/6.1.0/Heiamer.DotIsle.locale.en-US.yaml": "PackageVersion: 6.1.0\n",
                "packaging/winget/manifests/h/Heiamer/DotIsle/6.1.0/Heiamer.DotIsle.locale.zh-CN.yaml": "PackageVersion: 6.1.0\n",
                ".github/workflows/windows-cpp-release.yml": '        default: "5.5.9"\n',
            }
            for rel, content in files.items():
                p = fake / rel
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_text(content, encoding="utf-8")

            # 默认不阻断 workflow，但输出 workflow_warnings；且 6.1.0 搭配 Common-Controls 6.0.0.0 必须通过
            ok_default = vc.verify_version_consistency(fake)
            self.assertTrue(ok_default["ok"], msg=str(ok_default["errors"]))
            self.assertEqual(len(ok_default["workflow_warnings"]), 1)

            # 开启 check_workflows=True 时阻断 workflow 默认版本漂移
            bad_wf = vc.verify_version_consistency(fake, check_workflows=True)
            self.assertFalse(bad_wf["ok"])
            self.assertTrue(any("windows-cpp-release.yml" in e for e in bad_wf["errors"]))
            self.assertEqual(vc.main(["verify-versions", "--repo", str(fake), "--check-workflows"]), 1)

            # 顶层 <assemblyIdentity> 存在且版本等于 6.1.0.0 时通过，漂移时拦截
            (fake / "Go/settings-center/app.manifest").write_text(
                '<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">'
                "<assemblyIdentity type='win32' name='Heiamer.DotIsle.Center' version='6.1.0.0' />"
                "<dependency><dependentAssembly>"
                "<assemblyIdentity type='win32' name='Microsoft.Windows.Common-Controls' "
                "version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' />"
                "</dependentAssembly></dependency></assembly>\n",
                encoding="utf-8",
            )
            self.assertTrue(vc.verify_version_consistency(fake)["ok"])

            (fake / "Go/settings-center/app.manifest").write_text(
                '<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">'
                "<assemblyIdentity type='win32' name='Heiamer.DotIsle.Center' version='6.0.0.0' />"
                "<dependency><dependentAssembly>"
                "<assemblyIdentity type='win32' name='Microsoft.Windows.Common-Controls' "
                "version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' />"
                "</dependentAssembly></dependency></assembly>\n",
                encoding="utf-8",
            )
            bad_top_id = vc.verify_version_consistency(fake)
            self.assertFalse(bad_top_id["ok"])
            self.assertTrue(any("assemblyIdentity.version" in e for e in bad_top_id["errors"]))

            # 畸形 XML 必须清晰报错拦截而不抛未捕获异常
            (fake / "Go/settings-center/app.manifest").write_text("<assembly><broken", encoding="utf-8")
            bad_xml = vc.verify_version_consistency(fake)
            self.assertFalse(bad_xml["ok"])
            self.assertTrue(any("XML 解析失败" in e for e in bad_xml["errors"]))

            # 非 workflow 文件漂移必须立即拦截（含 Portable.json、误改 Common-Controls=6.1.0.0、C++ .cpp/.inl 硬编码、Scoop 与 WinGet 清单）
            (fake / "Cpp/island-core/Portable.json").write_text('{"portable":true,"version":"5.6.4"}\n', encoding="utf-8")
            (fake / "Go/settings-center/app.manifest").write_text(
                "<assembly><dependency><dependentAssembly>"
                "<assemblyIdentity type='win32' name='Microsoft.Windows.Common-Controls' "
                "version='6.1.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' />"
                "</dependentAssembly></dependency></assembly>\n",
                encoding="utf-8",
            )
            (fake / "Cpp/island-core/src/regressed.cpp").write_text(
                'const wchar_t* ua = L"DotIsle/5.6.4";\n', encoding="utf-8"
            )
            (fake / "Cpp/island-core/src/regressed_widget.inl").write_text(
                'constexpr const char* kModuleVersion = "6.1.0";\n', encoding="utf-8"
            )
            (fake / "build/installer_cpp.iss").write_text('#define AppVersion "5.6.4"\n', encoding="utf-8")
            (fake / "sdk/python/pyproject.toml").write_text('[project]\nversion = "5.6.4"\n', encoding="utf-8")
            (fake / "packaging/scoop/dotisle.json").write_text('{"version": "5.6.4"}\n', encoding="utf-8")
            (
                fake
                / "packaging/winget/manifests/h/Heiamer/DotIsle/6.1.0/Heiamer.DotIsle.installer.yaml"
            ).write_text("PackageVersion: 5.6.4\n", encoding="utf-8")
            bad_drift = vc.verify_version_consistency(fake)
            self.assertFalse(bad_drift["ok"])
            joined = "\n".join(bad_drift["errors"])
            self.assertIn("Cpp/island-core/Portable.json", joined)
            self.assertIn("Go/settings-center/app.manifest", joined)
            self.assertIn("Common-Controls", joined)
            self.assertIn("Cpp/island-core/src/regressed.cpp", joined)
            self.assertIn("Cpp/island-core/src/regressed_widget.inl", joined)
            self.assertIn("build/installer_cpp.iss", joined)
            self.assertIn("sdk/python/pyproject.toml", joined)
            self.assertIn("packaging/scoop/dotisle.json", joined)
            self.assertIn("Heiamer.DotIsle.installer.yaml", joined)


if __name__ == "__main__":
    unittest.main()
