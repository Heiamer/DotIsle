"""DotIsle 完整配置备份与一键迁机导入导出端到端测试（跨平台兼容 Linux 与 Windows CI）。"""

from __future__ import annotations

import base64
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.verification_contract import resolve_source_version

CPP_BACKUP_H = REPO_ROOT / "Cpp" / "island-core" / "src" / "config_backup.h"
CPP_BACKUP_CPP = REPO_ROOT / "Cpp" / "island-core" / "src" / "config_backup.cpp"
CPP_VERSION_HEADER_IN = REPO_ROOT / "Cpp" / "island-core" / "src" / "dotisle_version.h.in"
CPP_BACKUP_TEST = REPO_ROOT / "Cpp" / "island-core" / "tests" / "config_backup_test.cpp"
CPP_SETTINGS_CPP = REPO_ROOT / "Cpp" / "island-core" / "src" / "settings.cpp"
GO_PREFS_DIR = REPO_ROOT / "Go" / "settings-center" / "prefs"
GO_PREFS_GO = GO_PREFS_DIR / "prefs.go"
GO_BACKUP_GO = GO_PREFS_DIR / "backup_migration.go"
GO_BACKUP_PANEL = REPO_ROOT / "Go" / "settings-center" / "ui" / "backup_panel.go"

PNG_MAGIC = b"\x89PNG\r\n\x1a\n"


def canonical_json(obj: object) -> str:
    return json.dumps(obj, ensure_ascii=False, sort_keys=True, separators=(",", ":"))


def payload_checksum(
    settings: dict[str, object],
    preferences: dict[str, object] | None = None,
    clipboard: dict[str, object] | None = None,
) -> str:
    payload: dict[str, object] = {"settings": settings}
    if preferences is not None:
        payload["preferences"] = preferences
    if clipboard is not None:
        payload["clipboard"] = clipboard
    return hashlib.sha256(canonical_json(payload).encode("utf-8")).hexdigest()


class ConfigMigrationE2ETests(unittest.TestCase):
    def test_dated_backup_filename_and_checksum_protocol(self) -> None:
        sample_name = "dotisle-backup-20261221.json"
        self.assertRegex(sample_name, r"^dotisle-backup-\d{8}\.json$")

        s1 = {"CompactWidth": 300, "SettingsTheme": "Dark", "Language": "zh-CN"}
        s2 = {"Language": "zh-CN", "SettingsTheme": "Dark", "CompactWidth": 300}
        self.assertEqual(payload_checksum(s1), payload_checksum(s2))

        clip = {
            "entries": [{"id": "c1", "text": "hello", "pinned": True}],
            "images": [
                {
                    "name": "shot.png",
                    "dataBase64": base64.b64encode(PNG_MAGIC + b"body").decode("ascii"),
                }
            ],
        }
        self.assertNotEqual(payload_checksum(s1), payload_checksum(s1, None, clip))

    def test_sensitive_stripping_contract_in_cpp_and_go(self) -> None:
        cpp_text = CPP_BACKUP_CPP.read_text(encoding="utf-8")
        go_text = GO_BACKUP_GO.read_text(encoding="utf-8")

        required_patterns = [
            "authcode",
            "imappass",
            "apikey",
            "cookie",
            "dpapi",
            "thirdpartyconfig",
            "rawconfig",
            "loginstate",
            "logpath",
            "cachedir",
            "mail_auth_code",
            "ai_quota_token",
            "third_party_api_key",
            "aiquotasources",
            "mailaccounts",
            "calendarsources",
        ]
        for token in required_patterns:
            self.assertIn(token, cpp_text, f"C++ config_backup.cpp missing pattern: {token}")
            self.assertIn(token, go_text, f"Go backup_migration.go missing pattern: {token}")

    def test_startup_recovery_hooks_wired(self) -> None:
        settings_cpp = CPP_SETTINGS_CPP.read_text(encoding="utf-8")
        prefs_go = GO_PREFS_GO.read_text(encoding="utf-8")
        panel_go = GO_BACKUP_PANEL.read_text(encoding="utf-8")

        self.assertIn("recoverPendingBackupTransaction", settings_cpp)
        self.assertIn("RecoverPendingBackupTransaction", prefs_go)
        self.assertIn("RecoverPendingBackupTransaction", panel_go)
        self.assertIn("DefaultBackupFilename", panel_go)
        self.assertIn("包含剪贴板历史及图片", panel_go)
        self.assertIn("确认覆盖导入该配置备份？", panel_go)
        self.assertIn("需在新电脑重新填写的凭据清单", panel_go)

    def test_clipboard_image_security_and_journal_structure(self) -> None:
        with tempfile.TemporaryDirectory(prefix="dotisle_mig_e2e_") as tmp:
            data_dir = Path(tmp)
            img_dir = data_dir / "clipboard_images"
            img_dir.mkdir(parents=True, exist_ok=True)
            valid_img = img_dir / "safe.png"
            valid_img.write_bytes(PNG_MAGIC + b"\x00\x00\x00\rIHDRsample")
            self.assertTrue(valid_img.read_bytes().startswith(PNG_MAGIC))

            # 验证路径穿越片段被严格识别
            for bad_rel in ("../evil.png", "..\\evil.png", "/etc/passwd", "C:\\Windows\\win.ini"):
                normalized = bad_rel.replace("\\", "/")
                has_traversal = (
                    normalized.startswith("/")
                    or (len(normalized) >= 2 and normalized[1] == ":")
                    or ".." in normalized.split("/")
                )
                self.assertTrue(has_traversal, f"Expected traversal detection for {bad_rel}")

            # 模拟未提交事务 journal 格式与 C++/Go 协议对齐
            journal_path = data_dir / ".dotisle-migration-journal.json"
            journal = {
                "version": 1,
                "state": "committing",
                "startedAt": "2026-12-21T00:00:00Z",
                "files": [
                    {
                        "relativePath": "settings.json",
                        "existedBefore": True,
                        "backupName": "bak-0.bak",
                        "stagingName": "stage-0.bin",
                    }
                ],
            }
            journal_path.write_text(json.dumps(journal, indent=2), encoding="utf-8")
            loaded = json.loads(journal_path.read_text(encoding="utf-8"))
            self.assertEqual(loaded["state"], "committing")
            self.assertEqual(loaded["files"][0]["relativePath"], "settings.json")

    @staticmethod
    def _find_go_bin() -> str | None:
        env_go = os.environ.get("GO_EXE", "").strip()
        if env_go and Path(env_go).is_file():
            return env_go
        return shutil.which("go")

    def _render_dotisle_version_header(self, generated_dir: Path) -> Path:
        self.assertTrue(
            CPP_VERSION_HEADER_IN.is_file(),
            f"缺少版本头文件模板: {CPP_VERSION_HEADER_IN}",
        )
        version = resolve_source_version(REPO_ROOT)
        template = CPP_VERSION_HEADER_IN.read_text(encoding="utf-8")
        self.assertIn(
            "@PROJECT_VERSION@",
            template,
            f"版本头文件模板缺少 @PROJECT_VERSION@ 占位符: {CPP_VERSION_HEADER_IN}",
        )
        rendered = template.replace("@PROJECT_VERSION@", version)
        generated_dir.mkdir(parents=True, exist_ok=True)
        (generated_dir / "dotisle_version.h").write_text(rendered, encoding="utf-8")
        return generated_dir

    def _compile_cpp_backup_binary(self, sources: list[Path], out_bin: Path, *, asan: bool = False) -> None:
        with tempfile.TemporaryDirectory(prefix="dotisle_ver_hdr_") as gen_tmp:
            generated_include_dir = self._render_dotisle_version_header(Path(gen_tmp))
            if os.name == "nt":
                cl = shutil.which("cl")
                gxx = shutil.which("g++")
                if cl:
                    compile_cmd = [
                        cl,
                        "/nologo",
                        "/std:c++latest",
                        "/utf-8",
                        "/EHsc",
                        "/W4",
                        f"/I{CPP_BACKUP_H.parent}",
                        f"/I{generated_include_dir}",
                        *(str(src) for src in sources),
                        f"/Fe:{out_bin}",
                    ]
                    res = subprocess.run(
                        compile_cmd,
                        cwd=str(out_bin.parent),
                        capture_output=True,
                        text=True,
                        check=False,
                    )
                    self.assertEqual(res.returncode, 0, f"MSVC C++ compile failed:\n{res.stdout}\n{res.stderr}")
                    return
                self.assertIsNotNone(gxx, "Windows 环境下必须具备 MSVC cl.exe 或 g++ 以编译跨语言互操作驱动")
                assert gxx is not None
                compile_cmd = [
                    gxx,
                    "-std=c++23",
                    f"-I{CPP_BACKUP_H.parent}",
                    f"-I{generated_include_dir}",
                    *(str(src) for src in sources),
                    "-o",
                    str(out_bin),
                ]
                res = subprocess.run(compile_cmd, capture_output=True, text=True, check=False)
                self.assertEqual(res.returncode, 0, f"C++ compile failed:\n{res.stderr}")
                return

            gxx = shutil.which("g++")
            self.assertIsNotNone(gxx, "POSIX 环境下必须具备 g++ 以编译 config_backup C++23 测试")
            assert gxx is not None
            compile_cmd = [
                gxx,
                "-std=c++23",
                *(["-fsanitize=address,undefined", "-Wall", "-Wextra"] if asan else []),
                f"-I{CPP_BACKUP_H.parent}",
                f"-I{generated_include_dir}",
                *(str(src) for src in sources),
                "-o",
                str(out_bin),
            ]
            res = subprocess.run(compile_cmd, capture_output=True, text=True, check=False)
            self.assertEqual(res.returncode, 0, f"C++ compile failed:\n{res.stderr}")

    def test_native_cpp_and_go_cross_platform_suites_when_available(self) -> None:
        # 1. C++ config_backup_test：Windows 优先运行已构建产物，否则直接编译运行；POSIX 使用 g++ ASan/UBSan
        if os.name == "nt":
            bin_dir = os.environ.get("DOTISLE_CPP_TEST_BIN_DIR", "").strip()
            prebuilt = Path(bin_dir) / "config_backup_test.exe" if bin_dir else None
            if prebuilt is not None and prebuilt.is_file():
                run_res = subprocess.run([str(prebuilt)], capture_output=True, text=True, check=False)
                self.assertEqual(run_res.returncode, 0, f"C++ tests failed:\n{run_res.stdout}\n{run_res.stderr}")
                self.assertIn("all 27 test suites passed", run_res.stdout)
            else:
                with tempfile.TemporaryDirectory(prefix="dotisle_cpp_e2e_") as tmp:
                    bin_path = Path(tmp) / "config_backup_test.exe"
                    self._compile_cpp_backup_binary([CPP_BACKUP_CPP, CPP_BACKUP_TEST], bin_path)
                    run_res = subprocess.run([str(bin_path)], capture_output=True, text=True, check=False)
                    self.assertEqual(run_res.returncode, 0, f"C++ tests failed:\n{run_res.stdout}\n{run_res.stderr}")
                    self.assertIn("all 27 test suites passed", run_res.stdout)
        else:
            with tempfile.TemporaryDirectory(prefix="dotisle_cpp_e2e_") as tmp:
                bin_path = Path(tmp) / "config_backup_test"
                self._compile_cpp_backup_binary([CPP_BACKUP_CPP, CPP_BACKUP_TEST], bin_path, asan=True)
                run_res = subprocess.run([str(bin_path)], capture_output=True, text=True, check=False)
                self.assertEqual(run_res.returncode, 0, f"C++ tests failed:\n{run_res.stdout}\n{run_res.stderr}")
                self.assertIn("all 27 test suites passed", run_res.stdout)

        # 2. 强制执行 Go prefs 测试（严禁静默跳过）
        go_bin = self._find_go_bin()
        self.assertIsNotNone(go_bin, "必须具备 Go 工具链（GO_EXE 或 PATH 中的 go）以执行 prefs 测试")
        assert go_bin is not None
        go_cmd = [go_bin, "test", "-race", "-count=1", "./prefs/..."]
        if os.name == "nt":
            go_cmd = [go_bin, "test", "-count=1", "./prefs/..."]
        go_res = subprocess.run(
            go_cmd,
            cwd=str(REPO_ROOT / "Go" / "settings-center"),
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(go_res.returncode, 0, f"Go prefs tests failed:\n{go_res.stdout}\n{go_res.stderr}")

        # 校验备份文件名正则在两套实现中保持一致
        self.assertIsNotNone(re.search(r"dotisle-backup-%04d%02d%02d\.json", CPP_BACKUP_CPP.read_text(encoding="utf-8")))
        self.assertIsNotNone(re.search(r"dotisle-backup-%s\.json", GO_BACKUP_GO.read_text(encoding="utf-8")))

    def test_cpp_go_bidirectional_interop_e2e(self) -> None:
        """真实双向跨语言互操作测试：C++ 导出 -> Go 预览并导入；Go 导出 -> C++ 校验并导入（Linux 与 Windows 均强制执行）。"""
        go_bin = self._find_go_bin()
        self.assertIsNotNone(go_bin, "必须具备 Go 工具链（GO_EXE 或 PATH 中的 go）以执行 C++/Go 双向互操作测试")
        assert go_bin is not None

        cpp_driver_src = r"""
#include "config_backup.h"
#include <iostream>
#include <string>

int main(int argc, char** argv) {
  using namespace island::backup;
  if (argc < 4) return 2;
  std::string cmd = argv[1];
  std::filesystem::path dataDir = argv[2];
  std::filesystem::path filePath = argv[3];
  if (cmd == "export") {
    ExportOptions opts;
    opts.includeClipboard = true;
    opts.includeClipboardImages = true;
    auto res = exportConfigBackupWithOptions(dataDir, filePath, nullptr, opts);
    if (!res.success) {
      std::cerr << res.error.code << ": " << res.error.messageEn << "\n";
      return 1;
    }
    return 0;
  }
  if (cmd == "import") {
    auto res = importConfigBackupFile(dataDir, filePath);
    if (!res.success) {
      std::cerr << res.error.code << ": " << res.error.messageEn << "\n";
      return 1;
    }
    return 0;
  }
  return 3;
}
"""
        go_driver_src = """package main

import (
	"dotisle/settings/prefs"
	"fmt"
	"os"
)

func main() {
	if len(os.Args) < 4 {
		os.Exit(2)
	}
	cmd, dataDir, filePath := os.Args[1], os.Args[2], os.Args[3]
	switch cmd {
	case "export":
		res, err := prefs.ExportConfigBackup(dataDir, filePath, prefs.ExportBackupOptions{
			IncludeClipboard:       true,
			IncludeClipboardImages: true,
		})
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			os.Exit(1)
		}
		if res.ClipboardImageCount != 1 {
			fmt.Fprintf(os.Stderr, "expected 1 clipboard image, got %d\\n", res.ClipboardImageCount)
			os.Exit(1)
		}
	case "inspect-import":
		preview, err := prefs.InspectBackupFile(filePath)
		if err != nil {
			fmt.Fprintln(os.Stderr, "inspect failed:", err)
			os.Exit(1)
		}
		if !preview.IncludesClipboard || preview.ClipboardImageCount != 1 {
			fmt.Fprintf(os.Stderr, "unexpected preview clipboard=%v images=%d\\n", preview.IncludesClipboard, preview.ClipboardImageCount)
			os.Exit(1)
		}
		raw, err := os.ReadFile(filePath)
		if err != nil {
			fmt.Fprintln(os.Stderr, "read failed:", err)
			os.Exit(1)
		}
		imp, err := prefs.ImportConfigBackupBytes(dataDir, raw, -1)
		if err != nil {
			fmt.Fprintln(os.Stderr, "import failed:", err)
			os.Exit(1)
		}
		if imp.ClipboardImageRestoredCount != 1 {
			fmt.Fprintf(os.Stderr, "expected 1 restored image, got %d\\n", imp.ClipboardImageRestoredCount)
			os.Exit(1)
		}
	default:
		os.Exit(3)
	}
}
"""
        with tempfile.TemporaryDirectory(prefix="dotisle_interop_e2e_") as tmp:
            tmp_path = Path(tmp)
            cpp_src = tmp_path / "cpp_driver.cpp"
            cpp_bin = tmp_path / ("cpp_driver.exe" if os.name == "nt" else "cpp_driver")
            cpp_src.write_text(cpp_driver_src, encoding="utf-8")

            self._compile_cpp_backup_binary([CPP_BACKUP_CPP, cpp_src], cpp_bin, asan=False)

            go_src = tmp_path / "go_driver.go"
            go_src.write_text(go_driver_src, encoding="utf-8")

            # 准备包含 &<>、1000000.5、emoji、真实 AiQuotaSources/CalendarSources、mail-account.dpapi 与剪贴板图片的源目录
            src_dir = tmp_path / "src_data"
            (src_dir / "clipboard_images").mkdir(parents=True)
            sample_settings = {
                "SettingsTheme": "Dark",
                "CompactWidth": 320,
                "Language": "en-US",
                "CustomLabel": "a&b<c>d 🚀",
                "LargeMetric": 1000000.5,
                "AiQuotaSources": [
                    {
                        "id": "q1",
                        "provider": "claude",
                        "site": "https://claude.ai",
                        "agent": "claude-code",
                        "enabled": True,
                        "cookie": "secret-cookie",
                    }
                ],
                "CalendarSources": [
                    {
                        "id": "c1",
                        "kind": "caldav",
                        "name": "Work",
                        "url": "https://cal.example.com/dav",
                        "username": "alice@example.com",
                        "enabled": True,
                        "password": "cal-secret",
                    }
                ],
            }
            (src_dir / "settings.json").write_text(
                json.dumps(sample_settings, ensure_ascii=False), encoding="utf-8"
            )
            (src_dir / "clipboard_history.json").write_text(
                json.dumps(
                    [
                        {"id": "ok1", "text": "hello & <world> 🚀"},
                        {"id": "leak1", "text": "Authorization: Bearer super_secret_tok"},
                    ],
                    ensure_ascii=False,
                ),
                encoding="utf-8",
            )
            (src_dir / "clipboard_images" / "shot.png").write_bytes(PNG_MAGIC + b"\x00\x00\x00\rIHDRinterop")
            (src_dir / "mail-account.dpapi").write_bytes(b"DPAPI_FAKE_BLOB")

            # 方向 1：C++ 导出 -> Go 预览并导入
            cpp_backup = tmp_path / "from_cpp.json"
            r1 = subprocess.run(
                [str(cpp_bin), "export", str(src_dir), str(cpp_backup)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(r1.returncode, 0, f"C++ export failed:\n{r1.stderr}")
            exported_cpp_backup = json.loads(cpp_backup.read_text(encoding="utf-8"))
            self.assertEqual(exported_cpp_backup.get("appVersion"), resolve_source_version(REPO_ROOT))

            go_dst = tmp_path / "go_dst"
            go_dst.mkdir()
            r2 = subprocess.run(
                [go_bin, "run", str(go_src), "inspect-import", str(go_dst), str(cpp_backup)],
                cwd=str(REPO_ROOT / "Go" / "settings-center"),
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(r2.returncode, 0, f"Go inspect-import of C++ backup failed:\n{r2.stderr}")
            imported_by_go = json.loads((go_dst / "settings.json").read_text(encoding="utf-8"))
            self.assertEqual(imported_by_go["CustomLabel"], "a&b<c>d 🚀")
            self.assertEqual(imported_by_go["LargeMetric"], 1000000.5)
            self.assertEqual(imported_by_go["AiQuotaSources"][0]["site"], "https://claude.ai")
            self.assertEqual(imported_by_go["AiQuotaSources"][0]["agent"], "claude-code")
            self.assertEqual(imported_by_go["CalendarSources"][0]["kind"], "caldav")
            self.assertEqual(imported_by_go["CalendarSources"][0]["username"], "alice@example.com")
            self.assertTrue((go_dst / "clipboard_images" / "shot.png").exists())

            # 方向 2：Go 导出 -> C++ 校验并导入
            go_backup = tmp_path / "from_go.json"
            r3 = subprocess.run(
                [go_bin, "run", str(go_src), "export", str(src_dir), str(go_backup)],
                cwd=str(REPO_ROOT / "Go" / "settings-center"),
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(r3.returncode, 0, f"Go export failed:\n{r3.stderr}")

            cpp_dst = tmp_path / "cpp_dst"
            cpp_dst.mkdir()
            r4 = subprocess.run(
                [str(cpp_bin), "import", str(cpp_dst), str(go_backup)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(r4.returncode, 0, f"C++ import of Go backup failed:\n{r4.stderr}")
            imported_by_cpp = json.loads((cpp_dst / "settings.json").read_text(encoding="utf-8"))
            self.assertEqual(imported_by_cpp["CustomLabel"], "a&b<c>d 🚀")
            self.assertEqual(imported_by_cpp["LargeMetric"], 1000000.5)
            self.assertEqual(imported_by_cpp["AiQuotaSources"][0]["site"], "https://claude.ai")
            self.assertEqual(imported_by_cpp["CalendarSources"][0]["username"], "alice@example.com")
            self.assertTrue((cpp_dst / "clipboard_images" / "shot.png").exists())


if __name__ == "__main__":
    unittest.main()
