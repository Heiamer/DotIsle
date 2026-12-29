<#
.SYNOPSIS
    DotIsle v6.0.0 全功能一键自动化验收测试总控脚本。
.DESCRIPTION
    依次执行：
    1. C++ 核心全量 CTest（含 PR #350-#353 安全/模糊测试与回归测试）；
    2. Go 控制中心 gofmt / go vet / 全量 go test（含离线诊断、备份校验与硬件渲染回归）；
    3. Python 全量实机真进程 E2E 门禁（qa_full_e2e_gate.py -> qa_process_e2e.py，覆盖
       clean_install / upgrade / corrupted / ipc_and_shell_regression /
       http_hook_security / notification_lifecycle / offline_diagnostics /
       quick_reminder_and_update_reminder / single_instance_handoff）。
#>
param(
    [string]$SourceDir = (Resolve-Path "$PSScriptRoot\..").Path,
    [string]$BinaryDir = (Join-Path (Resolve-Path "$PSScriptRoot\..").Path "dist\DotIsle-6.0.0"),
    [string]$ReportPath = "$env:TEMP\dotisle_v600_feature_report.json"
)

$ErrorActionPreference = "Stop"

Write-Host "============================================================" -ForegroundColor Cyan
Write-Host "  DotIsle v6.0.0 全功能一键自动化验收测试" -ForegroundColor Cyan
Write-Host "  SourceDir : $SourceDir"
Write-Host "  BinaryDir : $BinaryDir"
Write-Host "============================================================" -ForegroundColor Cyan

# Step 1: C++ 全量 CTest
Write-Host "`n[1/3] 运行 C++ 核心全量 CTest (含 fuzz / HTTP Hook / 通知 / 提醒 / 单实例)..." -ForegroundColor Yellow
$cppBuild = Join-Path $SourceDir "Cpp\island-core\build-vs2022"
if (-not (Test-Path $cppBuild)) {
    throw "未找到 C++ 构建目录: $cppBuild，请先完成 CMake 编译。"
}
& ctest --test-dir $cppBuild -C Release --output-on-failure
if ($LASTEXITCODE -ne 0) {
    throw "C++ CTest 失败，退出码: $LASTEXITCODE"
}

# Step 2: Go 控制中心全量测试（经 build.cmd 完整执行 gofmt / mygo-patch / go vet / go test ./... / 硬件渲染回归）
Write-Host "`n[2/3] 运行 Go 控制中心全量构建、单元测试与硬件渲染回归..." -ForegroundColor Yellow
Push-Location (Join-Path $SourceDir "Go\settings-center")
try {
    & cmd /c "build.cmd"
    if ($LASTEXITCODE -ne 0) { throw "Go build.cmd 测试失败，退出码: $LASTEXITCODE" }
} finally {
    Pop-Location
}

# Step 3: Python 隔离管道全量真进程 E2E 门禁（含 PR #350-#353 五大实机场景）
Write-Host "`n[3/3] 运行 Python 隔离管道全量真进程 E2E 门禁 (qa_full_e2e_gate.py)..." -ForegroundColor Yellow
$pyGate = Join-Path $SourceDir "tests\qa_full_e2e_gate.py"
& python $pyGate --repo $SourceDir --runtime $BinaryDir --report $ReportPath
if ($LASTEXITCODE -ne 0) {
    throw "Python 真进程 E2E 门禁失败，退出码: $LASTEXITCODE"
}

Write-Host "`n============================================================" -ForegroundColor Green
Write-Host "  ALL_FEATURE_TESTS=PASS" -ForegroundColor Green
Write-Host "  E2E 报告已保存至: $ReportPath" -ForegroundColor Green
Write-Host "============================================================" -ForegroundColor Green
