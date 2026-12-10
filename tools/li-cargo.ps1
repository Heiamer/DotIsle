$CargoArgs=@($args)
if($CargoArgs.Count -eq 0){throw 'Cargo arguments are required.'}
$ErrorActionPreference='Stop'
$ProjectRoot = Split-Path $PSScriptRoot -Parent
$ToolchainRoot = Join-Path $env:USERPROFILE '.rustup/toolchains/stable-x86_64-pc-windows-gnu'
if ($env:DOTISLE_RUST_TOOLCHAIN) { $ToolchainRoot = Join-Path $env:USERPROFILE ('.rustup/toolchains/' + $env:DOTISLE_RUST_TOOLCHAIN) }
$env:PATH = (Join-Path $ToolchainRoot 'bin') + ';' + (Join-Path $ToolchainRoot 'lib/rustlib/x86_64-pc-windows-gnu/bin/self-contained') + ';' + $env:PATH
if ($env:DOTISLE_TARGET_DIR) { $env:CARGO_TARGET_DIR = $env:DOTISLE_TARGET_DIR } else { $env:CARGO_TARGET_DIR = Join-Path $ProjectRoot 'target' }
if ($env:DOTISLE_CC) { $env:CC = $env:DOTISLE_CC } else { $env:CC = Join-Path $ProjectRoot 'tools/zig-cc.cmd' }
# Rust performs the final link, so the C archive must not require Zig's UBSan runtime.
if (-not $env:CFLAGS) { $env:CFLAGS = '-O2 -fno-sanitize=undefined' }
$DllTool=$env:DOTISLE_DLLTOOL
if(-not $DllTool){$command=Get-Command llvm-dlltool.exe -ErrorAction SilentlyContinue;if($command){$DllTool=$command.Source}}
if(-not $DllTool -or -not (Test-Path -LiteralPath $DllTool)){throw 'Install LLVM llvm-dlltool.exe on PATH, or set DOTISLE_DLLTOOL to its absolute path.'}
$ArchiveTool=$env:DOTISLE_AR
if(-not $ArchiveTool){
  foreach($candidate in @((Join-Path $ToolchainRoot 'lib/rustlib/x86_64-pc-windows-gnu/bin/llvm-ar.exe'),(Join-Path (Split-Path $DllTool -Parent) 'llvm-ar.exe'))){
    if(Test-Path -LiteralPath $candidate){$ArchiveTool=$candidate;break}
  }
}
if(-not $ArchiveTool){$command=Get-Command llvm-ar.exe -ErrorAction SilentlyContinue;if($command){$ArchiveTool=$command.Source}}
if(-not $ArchiveTool -or -not (Test-Path -LiteralPath $ArchiveTool)){throw 'Install LLVM llvm-ar.exe, or set DOTISLE_AR to its absolute path.'}
$env:AR=$ArchiveTool
$LinkerPath=Join-Path $ToolchainRoot 'lib/rustlib/x86_64-pc-windows-gnu/bin/rust-lld.exe'
$BuildSupport=$env:DOTISLE_BUILD_SUPPORT
# 默认使用相对于 Rust/ 目录的相对路径，避免不同 worktree/克隆目录绝对路径变化触发 Cargo 全量重编
if ($BuildSupport) {
  $ShlwapiLib = "$BuildSupport/build/shlwapi"
  $Ktmw32Lib = "$BuildSupport/build/ktmw32"
} else {
  $ShlwapiLib = '../build/shlwapi'
  $Ktmw32Lib = '../build/ktmw32'
}
$Encoded=@('-C','target-feature=+crt-static','-C',"dlltool=$DllTool",'-C',"linker=$LinkerPath",'-C','linker-flavor=ld.lld','-L',"native=$ShlwapiLib",'-L',"native=$Ktmw32Lib")
$env:CARGO_ENCODED_RUSTFLAGS=$Encoded -join [char]31
Push-Location (Join-Path $ProjectRoot 'Rust')
try { & (Join-Path $ToolchainRoot 'bin/cargo.exe') @CargoArgs; exit $LASTEXITCODE } finally { Pop-Location }
