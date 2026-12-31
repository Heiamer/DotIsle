"""SDK 安全边界与 PowerShell/Python 命令契约同步自动化测试。"""

from __future__ import annotations

import re
import shutil
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
GO_COMMANDS_FILE = ROOT / "Go" / "settings-center" / "localapi" / "commands.go"
PS_MODULE_FILE = ROOT / "sdk" / "powershell" / "DotIsle" / "DotIsle.psm1"
PS_MANIFEST_FILE = ROOT / "sdk" / "powershell" / "DotIsle" / "DotIsle.psd1"
PY_SDK_DIR = ROOT / "sdk" / "python"

if str(PY_SDK_DIR) not in sys.path:
    sys.path.insert(0, str(PY_SDK_DIR))

import dotisle  # noqa: E402


def parse_go_feature_commands() -> dict[str, list[str]]:
    text = GO_COMMANDS_FILE.read_text(encoding="utf-8")
    return {
        group: re.findall(r'"([A-Za-z]+)"', body)
        for group, body in re.findall(r'"(\w+)":\s*\{([^}]*)\}', text)
    }


def parse_ps_command_groups() -> dict[str, list[str]]:
    text = PS_MODULE_FILE.read_text(encoding="utf-8")
    match = re.search(
        r"\$script:DotIsleCommandGroups\s*=\s*\[ordered\]@\{(.*?)\n\}",
        text,
        re.DOTALL,
    )
    if not match:
        raise AssertionError("未在 DotIsle.psm1 中找到 $script:DotIsleCommandGroups")
    block = match.group(1)
    groups: dict[str, list[str]] = {}
    for group, body in re.findall(r"^\s*(\w+)\s*=\s*@\(([^)]*)\)", block, re.MULTILINE):
        groups[group] = re.findall(r"'([A-Za-z]+)'", body)
    return groups


def parse_ps_list_block(text: str, marker: str) -> list[str]:
    match = re.search(rf"{marker}\s*@\((.*?)\)", text, re.DOTALL)
    if not match:
        raise AssertionError(f"未找到导出列表块: {marker}")
    return re.findall(r"'(DotIsle-[A-Za-z0-9]+)'", match.group(1))


class SdkCommandContractSyncTests(unittest.TestCase):
    def test_powershell_and_python_command_groups_match_go_localapi_100_percent(self):
        go_commands = parse_go_feature_commands()
        ps_commands = parse_ps_command_groups()
        py_commands = {group: list(names) for group, names in dotisle.COMMANDS.items()}

        self.assertGreaterEqual(
            sum(len(v) for v in go_commands.values()),
            145,
            "Go localapi/commands.go 公开命令总数应不少于 145 条",
        )
        self.assertEqual(
            ps_commands,
            go_commands,
            "PowerShell SDK 的 $script:DotIsleCommandGroups 与 Go localapi/commands.go 存在漂移",
        )
        self.assertEqual(
            py_commands,
            go_commands,
            "Python SDK 的 COMMANDS 与 Go localapi/commands.go 存在漂移",
        )

    def test_every_go_command_has_powershell_wrapper_and_manifest_exports_match(self):
        go_commands = parse_go_feature_commands()
        all_go_cmds = {cmd for cmds in go_commands.values() for cmd in cmds}

        psm1 = PS_MODULE_FILE.read_text(encoding="utf-8")
        psd1 = PS_MANIFEST_FILE.read_text(encoding="utf-8")

        defined_funcs = re.findall(
            r"^\s*function\s+(DotIsle-[A-Za-z0-9]+)\s*\{", psm1, re.MULTILINE
        )
        exported_psm1 = parse_ps_list_block(psm1, r"Export-ModuleMember\s+-Function")
        exported_psd1 = parse_ps_list_block(psd1, r"FunctionsToExport\s*=")

        self.assertEqual(
            len(defined_funcs),
            len(set(defined_funcs)),
            "DotIsle.psm1 中存在重复定义的 DotIsle-* 函数",
        )
        self.assertEqual(
            len(exported_psm1),
            len(set(exported_psm1)),
            "DotIsle.psm1 的 Export-ModuleMember 存在重复项",
        )
        self.assertEqual(
            len(exported_psd1),
            len(set(exported_psd1)),
            "DotIsle.psd1 的 FunctionsToExport 存在重复项",
        )
        self.assertEqual(
            set(defined_funcs),
            set(exported_psm1),
            "DotIsle.psm1 定义的公开函数集合与 Export-ModuleMember 不一致",
        )
        self.assertEqual(
            set(exported_psm1),
            set(exported_psd1),
            "DotIsle.psm1 与 DotIsle.psd1 的导出函数列表不一致",
        )

        # 收集所有 PowerShell 封装函数实际调用的命令名（含 DotIsle-SetIslandState 的 switch 映射）
        invoked_cmds = set(re.findall(r"Invoke-DotIsleCommand\s+-Name\s+'([A-Za-z]+)'", psm1))
        for mapped in ("expand", "collapse", "toggleVisibility"):
            if f"'{mapped}'" in psm1:
                invoked_cmds.add(mapped)

        missing = sorted(all_go_cmds - invoked_cmds)
        self.assertEqual(
            missing,
            [],
            f"PowerShell SDK 缺少以下 Go localapi 命令的封装函数: {missing}",
        )

    def test_every_go_command_has_python_typed_wrapper_and_powershell_param_contracts(self):
        go_commands = parse_go_feature_commands()
        all_go_cmds = {cmd for cmds in go_commands.values() for cmd in cmds}

        py_src = (PY_SDK_DIR / "dotisle" / "__init__.py").read_text(encoding="utf-8")
        py_invoked = set(re.findall(r'self\.command\("([A-Za-z]+)"', py_src))
        for mapped in ("expand", "collapse", "toggleVisibility"):
            if f'"{mapped}"' in py_src:
                py_invoked.add(mapped)
        missing_py = sorted(all_go_cmds - py_invoked)
        self.assertEqual(
            missing_py,
            [],
            f"Python SDK 缺少以下 Go localapi 命令的类型化方法: {missing_py}",
        )

        psm1 = PS_MODULE_FILE.read_text(encoding="utf-8-sig")
        ext_match = re.search(r"function DotIsle-EnableExtension\s*\{(.*?)\n\}", psm1, re.DOTALL)
        self.assertIsNotNone(ext_match)
        self.assertIn("'calendar'", ext_match.group(1))

        stage_match = re.search(r"function DotIsle-StageModule\s*\{(.*?)\n\}", psm1, re.DOTALL)
        self.assertIsNotNone(stage_match)
        self.assertIn("[Parameter(Mandatory)][string]$Path", stage_match.group(1))
        self.assertIn("path = $Path", stage_match.group(1))

        media_match = re.search(r"function DotIsle-InvokeMediaAction\s*\{(.*?)\n\}", psm1, re.DOTALL)
        self.assertIsNotNone(media_match)
        for token in ("'Repeat'", "'Shuffle'", "'CycleSession'", "cycleSession"):
            self.assertIn(token, media_match.group(1))


class PowerShellAndPythonSecurityHardeningTests(unittest.TestCase):
    def test_powershell_public_commands_forward_portable_mode(self):
        # Windows PowerShell 5.1 依靠 BOM 正确识别带有中文的模块与清单。
        for path in (PS_MODULE_FILE, PS_MANIFEST_FILE):
            self.assertTrue(path.read_bytes().startswith(bytes.fromhex("efbbbf")), path.name)
        public = PS_MODULE_FILE.read_text(encoding="utf-8-sig").split("function DotIsle-")[1:]
        self.assertTrue(public)
        for block in public:
            name = block.split()[0]
            self.assertIn("[switch]$Portable", block, name)
            calls = [line for line in block.splitlines() if "-DataDir $DataDir" in line]
            self.assertTrue(calls, name)
            for call in calls:
                self.assertIn("-Portable:$Portable", call, name)

        if shutil.which("pwsh"):
            subprocess.run(
                ["pwsh", "-NoProfile", "-NonInteractive", "-Command", """
                $ErrorActionPreference = 'Stop'
                $module = Import-Module ./DotIsle.psd1 -PassThru -DisableNameChecking
                if (!$module.ExportedFunctions.Count) { throw '模块未导出函数' }
                foreach ($fn in $module.ExportedFunctions.Values) {
                    if (!$fn.Parameters.ContainsKey('Portable')) { throw $fn.Name }
                }
                """], cwd=PS_MANIFEST_FILE.parent, check=True, timeout=30,
            )

    def test_powershell_sdk_enforces_loopback_no_redirect_and_appdata_first(self):
        psm1 = PS_MODULE_FILE.read_text(encoding="utf-8")

        # 1. 必须包含严格的 http://127.0.0.1:<1-65535> 校验函数并在发现/请求路径调用
        self.assertIn("function Assert-DotIsleLoopbackBaseUrl", psm1)
        self.assertIn("'^http://127\\.0\\.0\\.1:([1-9]\\d{0,4})/?$'", psm1)
        self.assertIn("$uri.Scheme -cne 'http'", psm1)
        self.assertIn("$uri.Host -cne '127.0.0.1'", psm1)
        self.assertIn("$uri.UserInfo", psm1)
        self.assertGreaterEqual(psm1.count("Assert-DotIsleLoopbackBaseUrl -BaseUrl"), 2)

        # 2. 所有 Invoke-RestMethod 调用必须强制携带 -MaximumRedirection 0
        rest_calls = re.findall(r"Invoke-RestMethod[^\r\n]+", psm1)
        self.assertGreaterEqual(len(rest_calls), 2)
        for call in rest_calls:
            self.assertIn(
                "-MaximumRedirection 0",
                call,
                f"Invoke-RestMethod 调用缺少 -MaximumRedirection 0: {call}",
            )

        # 3. Get-DotIsleEndpoint 必须默认优先 %APPDATA%\DotIsle\V3，仅在显式 -Portable 时回退 CWD
        ep_match = re.search(
            r"function Get-DotIsleEndpoint\s*\{(.*?)\n\}", psm1, re.DOTALL
        )
        self.assertIsNotNone(ep_match)
        ep_body = ep_match.group(1)
        self.assertIn("[switch]$Portable", ep_body)
        appdata_idx = ep_body.find("$env:APPDATA")
        portable_idx = ep_body.find("if ($Portable)")
        cwd_idx = ep_body.find("Data\\api-endpoint.json")
        self.assertGreater(appdata_idx, 0)
        self.assertGreater(portable_idx, appdata_idx)
        self.assertGreater(cwd_idx, portable_idx)

    def test_python_sdk_exposes_loopback_validator_and_no_redirect_handler(self):
        self.assertEqual(
            dotisle.validate_loopback_base_url("http://127.0.0.1:9001"),
            "http://127.0.0.1:9001",
        )
        for bad in (
            "https://127.0.0.1:9001",
            "http://evil.invalid:9001",
            "http://user:pw@127.0.0.1:9001",
            "http://127.0.0.1:70000",
        ):
            with self.assertRaises(dotisle.DotIsleError):
                dotisle.validate_loopback_base_url(bad)


if __name__ == "__main__":
    unittest.main()
