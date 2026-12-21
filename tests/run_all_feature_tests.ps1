<#
.SYNOPSIS
    DotIsle v5.6.3 全功能一键自动化验收测试总控脚本。
.DESCRIPTION
    依次执行：
    1. C++ 核心全量 CTest（含 PR #238 media_fallback、PR #240 ai_session 安全防回归测试）；
    2. Go 控制中心 gofmt / go vet / 全量 go test（含 IMAP TLS 读写标志、COUI 17 全页面、AI 会话审批卡片、智能邮箱工作台、硬件渲染回归）；
    3. Python 隔离管道真进程 E2E（着色器锁定、5 二进制清单、--check-renderer-build、--module-check、PR #238 降级、PR #240 会话接口、智能邮箱 2.0 上岛通知）。
#>
param(
    [string]$SourceDir = (Resolve-Path "$PSScriptRoot\..").Path,
    [string]$BinaryDir = "c:\Users\miku\Downloads\DotIsle-5.6.3-COUI17-Desktop-v36-Debug",
    [string]$ReportPath = "$env:TEMP\dotisle_v563_feature_report.json"
)

$ErrorActionPreference = "Stop"

Write-Host "============================================================" -ForegroundColor Cyan
Write-Host "  DotIsle v5.6.3 全功能一键自动化验收测试" -ForegroundColor Cyan
Write-Host "  SourceDir : $SourceDir"
Write-Host "  BinaryDir : $BinaryDir"
Write-Host "============================================================" -ForegroundColor Cyan

# Step 1: C++ 全量 CTest
Write-Host "`n[1/3] 运行 C++ 核心全量 CTest (含 media_fallback / ai_session)..." -ForegroundColor Yellow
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

# Step 3: Python 隔离管道真进程 E2E
Write-Host "`n[3/3] 运行 Python 隔离管道真进程 E2E (PR #238 / PR #240 / 智能邮箱 2.0 / 包内红线)..." -ForegroundColor Yellow
$pyScript = Join-Path $SourceDir "tests\verify_v563_features.py"
& python $pyScript --source-dir $SourceDir --binary-dir $BinaryDir --report $ReportPath
if ($LASTEXITCODE -ne 0) {
    throw "Python 真进程 E2E 测试失败，退出码: $LASTEXITCODE"
}

Write-Host "`n============================================================" -ForegroundColor Green
Write-Host "  ALL_FEATURE_TESTS=PASS" -ForegroundColor Green
Write-Host "  E2E 报告已保存至: $ReportPath" -ForegroundColor Green
Write-Host "============================================================" -ForegroundColor Green
