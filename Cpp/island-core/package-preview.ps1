param([string]$Build = 'build-native')
$ErrorActionPreference = 'Stop'
if ($Build -notmatch '^build[-a-zA-Z0-9]*$') { throw 'Use a build directory under island-core' }
$binary = Join-Path $PSScriptRoot $Build
$center = (Resolve-Path "$PSScriptRoot\..\..\Go\settings-center").Path
$nativeCenterSrc = (Resolve-Path "$PSScriptRoot\..\control-center").Path
$nativeCenterBuild = Join-Path $nativeCenterSrc $Build
$name = 'DotIsle-Native-Activities-x64-preview'
$stage = Join-Path $binary ('package-' + [guid]::NewGuid().ToString('N').Substring(0,8))
$runtime = Join-Path $stage $name
$archive = Join-Path $stage "$name.zip"
$extracted = Join-Path $stage 'verify'

function Check([string]$step) {
    if ($LASTEXITCODE) { throw "$step failed: $LASTEXITCODE" }
}
if ((Get-FileHash -LiteralPath "$PSScriptRoot\shaders\crystal.hlsl").Hash -ne '2D0DC9B2387C940DF35F32347C308656CE0D9F73C07CB6891137B86D896C82F3') {
    throw 'Energy v1 shader changed'
}
cmake -S $PSScriptRoot -B $binary -G 'Visual Studio 17 2022' -A x64
Check 'configure'
cmake --build $binary --config Release --parallel 4
Check 'native build'
ctest --test-dir $binary -C Release --output-on-failure
Check 'native tests'
cmake --install $binary --config Release --prefix $runtime
Check 'install'
cmake -S $nativeCenterSrc -B $nativeCenterBuild -G 'Visual Studio 17 2022' -A x64
Check 'native center configure'
cmake --build $nativeCenterBuild --config Release --parallel 4
Check 'native center build'
ctest --test-dir $nativeCenterBuild -C Release --output-on-failure
Check 'native center tests'
Copy-Item (Join-Path $nativeCenterBuild 'Release\DotIsle.Center.Native.exe') (Join-Path $runtime 'DotIsle.Center.Native.exe') -Force
$centerMod = Join-Path $stage 'center.mod'
go -C $center run ./cmd/mygo-patch -out $centerMod
Check 'Go mygo-patch'
go -C $center vet -modfile=$centerMod -tags=dotisle_mygo_fontfile ./...
Check 'Go vet'
go -C $center test -modfile=$centerMod -tags=dotisle_mygo_fontfile -count=1 -timeout=90s ./...
Check 'Go tests'
go -C $center build -modfile=$centerMod -tags=dotisle_mygo_fontfile -trimpath -ldflags '-s -w -H=windowsgui' -o "$runtime\LyricIsland.Center.exe" .
Check 'Go center build'
$expected = 'LyricIsland.exe','DotIsle.Updater.exe','dotisle_core.dll','dotisle_desktop.dll','DotIsle.Center.Native.exe','LyricIsland.Center.exe'
$images = Get-ChildItem -LiteralPath $runtime -Recurse -File | Where-Object Extension -In '.exe','.dll'
if (Compare-Object $expected $images.Name) { throw 'Unexpected native images' }
tar.exe -a -cf $archive -C $stage $name
Check 'archive'
$null = [IO.Directory]::CreateDirectory($extracted)
tar.exe -xf $archive -C $extracted
Check 'extract'
$copy = Join-Path $extracted $name
foreach ($file in Get-ChildItem -LiteralPath $runtime -File -Recurse) {
    $relative = $file.FullName.Substring($runtime.Length+1)
    if ((Get-FileHash -LiteralPath $file.FullName).Hash -ne (Get-FileHash -LiteralPath (Join-Path $copy $relative)).Hash) { throw "Hash mismatch $relative" }
}
go -C $center run -mod=readonly "$PSScriptRoot\tests\activities.go" "$copy\LyricIsland.exe"
Check 'activity protocol'
powershell -NoProfile -ExecutionPolicy Bypass -File "$PSScriptRoot\smoke.ps1" -Build $Build -Launcher -Idle -Edges -GoClient
Check 'edge and idle regression'
powershell -NoProfile -ExecutionPolicy Bypass -File "$PSScriptRoot\smoke.ps1" -Build $Build -Runtime $copy -Launcher -Media -GoClient
Check 'packaged SMTC'
Get-FileHash -LiteralPath $archive | Format-List Path,Hash
