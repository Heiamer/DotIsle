param([string]$Configuration = 'Release', [string]$Build = 'build-native', [string]$Runtime, [switch]$Launcher, [switch]$Idle, [switch]$GoClient, [switch]$Edges, [switch]$Media)
$ErrorActionPreference = 'Stop'
$dir = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot "$Build\$Configuration")).Path
if (!$Runtime) { $Runtime = $dir }
if ($Edges -and $Runtime -ne $dir) { throw 'Capture edges from the build directory only' }
$exe = Join-Path $Runtime 'island_poc.exe'
if ($Media) {
    if ($Idle -or $Edges) { throw 'Run demo checks separately from live media' }
    if (!(Test-Path "$dir\island_media_fixture.exe")) { throw 'Build the C++ SMTC fixture first' }
}
if ($GoClient) {
    $probe = Join-Path $dir 'pipe_probe.exe'
    go -C "$PSScriptRoot\..\..\Go\settings-center" build -mod=readonly -o $probe "$PSScriptRoot\tests\pipe.go"
    if ($LASTEXITCODE) { throw 'Go client build failed' }
}
if ($Launcher) {
    $exe = Join-Path $Runtime 'LyricIsland.exe'
    $check = Start-Process -FilePath $exe -ArgumentList '--module-check' -PassThru -Wait -WindowStyle Hidden
    if ($check.ExitCode) { throw 'Module check failed' }
}
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Runtime.InteropServices;
public static class IslandProbe {
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr window, uint msg, IntPtr wp, IntPtr lp);
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr window);
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
    [DllImport("user32.dll")] static extern int GetWindowRgn(IntPtr window, IntPtr region);
    [DllImport("gdi32.dll")] static extern IntPtr CreateRoundRectRgn(int left, int top, int right, int bottom, int width, int height);
    [DllImport("gdi32.dll")] static extern bool PtInRegion(IntPtr region, int px, int py);
    [DllImport("gdi32.dll")] static extern bool DeleteObject(IntPtr handle);
    public static string CheckEdge(IntPtr window, string file, int tier) {
        double scale = GetDpiForWindow(window) / 96.0;
        int width = new int[]{250,288,404,404}[tier];
        int height = new int[]{42,42,92,168}[tier];
        int left = (int)Math.Floor((480-width)*0.5*scale+0.5);
        int top = (int)Math.Floor(14*scale+0.5);
        int diameter = (int)Math.Floor((tier<2 ? 42 : 60)*scale+0.5);
        IntPtr oldRegion = CreateRoundRectRgn(left,top,left+(int)Math.Floor(width*scale+0.5)+1,top+(int)Math.Floor(height*scale+0.5)+1,diameter,diameter);
        IntPtr actual = CreateRoundRectRgn(0,0,2,2,1,1);
        try {
            if (GetWindowRgn(window,actual)==0) throw new Exception("No input region");
            if (tier==1 && (PtInRegion(actual,(int)(388*scale),(int)(35*scale)) || !PtInRegion(actual,(int)(413*scale),(int)(35*scale))))
                throw new Exception("Missing separate satellite hit region");
            int oldCut=0, cut=0, visible=0;
            using (Bitmap canvas = new Bitmap(file)) {
                if (tier==1 && (canvas.GetPixel((int)(388*scale),(int)(35*scale)).A!=0 || canvas.GetPixel((int)(413*scale),(int)(35*scale)).A==0))
                    throw new Exception("Satellite or transparent gap missing");
                for(int row=0; row<canvas.Height; row++) {
                    for(int col=0; col<canvas.Width; col++) {
                        if (canvas.GetPixel(col,row).A==0) continue;
                        visible++;
                        if (!PtInRegion(oldRegion,col,row)) oldCut++;
                        if (!PtInRegion(actual,col,row)) cut++;
                    }
                }
            }
            if (cut!=0 || visible==0) throw new Exception("Invalid mask, clipped pixels: "+cut);
            return "tier"+tier+" nonzero alpha pixels clipped, old mask="+oldCut+", current="+cut;
        } finally { DeleteObject(actual); DeleteObject(oldRegion); }
    }
}
'@ -ErrorAction SilentlyContinue
$old = $env:LYRICISLAND_TEST_PIPE
$oldCapture = $env:DOTISLE_POC_CAPTURE
$oldMedia = $env:DOTISLE_POC_MEDIA
$oldSource = $env:DOTISLE_POC_SOURCE
$oldData = $env:DOTISLE_POC_MEDIA_DIR
$env:DOTISLE_POC_MEDIA = '0'
if ($Edges) { $env:DOTISLE_POC_CAPTURE='1' }
$env:LYRICISLAND_TEST_PIPE = "LyricIsland.Settings.test.cpp.$PID"
function Request([string]$op, $value = $null) {
    $pipe = [IO.Pipes.NamedPipeClientStream]::new('.', $env:LYRICISLAND_TEST_PIPE, [IO.Pipes.PipeDirection]::InOut)
    try {
        $pipe.Connect(2500)
        $json = @{version=1;command=$op;value=$value} | ConvertTo-Json -Depth 12 -Compress
        $bytes = [Text.Encoding]::UTF8.GetBytes($json+"`n")
        $pipe.Write($bytes,0,$bytes.Length)
        $line = [IO.StreamReader]::new($pipe).ReadLineAsync()
        if (!$line.Wait(3000)) { throw 'Reply timeout' }
        $response = if ($PSVersionTable.PSVersion.Major -ge 7) {
            $line.Result | ConvertFrom-Json -AsHashtable
        } else {
            # Windows PowerShell cannot parse the case-only aliases in systemMetrics.
            ($line.Result -creplace '"memory(?:Used|Total)Gib":-?[0-9.]+(?:[eE][+-]?[0-9]+)?,?', '') -replace ',}', '}' | ConvertFrom-Json
        }
        if (!$response.success) { throw "Bad response: $($line.Result)" }
        return $response
    } finally { $pipe.Dispose() }
}
function Pointer([int]$msg, [double]$left, [double]$top) {
    $px = [int](($left+38)*$scale)
    $py = [int](($top+14)*$scale)
    if (![IslandProbe]::PostMessage($window,$msg,[IntPtr]::Zero,[IntPtr](($py -shl 16) + $px))) { throw 'Pointer dispatch failed' }
}
function Wait-Track([string]$name, [string]$line) {
    for ($attempt=0; $attempt -lt 60; $attempt++) {
        $snapshot = Request 'state'
        if ($snapshot.mediaMode -eq 'unavailable') { throw 'Media backend unavailable' }
        if ($snapshot.mediaMode -eq 'live' -and $snapshot.title -eq $name -and $snapshot.artist -eq 'Fixture singer' -and
            $snapshot.currentLine -eq $line -and $snapshot.hasCover -and $snapshot.isPlaying -and $snapshot.duration -eq 32) {
            return $snapshot
        }
        Start-Sleep -Milliseconds 200
    }
    throw "Timed out waiting for $name (mode=$($snapshot.mediaMode), titleMatch=$($snapshot.title -eq $name), lyricMatch=$($snapshot.currentLine -eq $line), cover=$($snapshot.hasCover), playing=$($snapshot.isPlaying), duration=$($snapshot.duration))"
}
function Toggle-Fixture([bool]$playing) {
    $snapshot = Request 'state'
    if ($snapshot.sourceId -notin @('island_media_fixture','island_media_fixture.exe') -or $snapshot.title -ne 'Second track' -or $snapshot.artist -ne 'Fixture singer' -or $fixture.HasExited) { throw 'Refusing to control an unknown session' }
    $reply = Request 'media' @{action='toggle'}
    if (!$reply.pending -or !$reply.commandId) { throw 'Missing command receipt' }
    for ($attempt=0; $attempt -lt 35; $attempt++) {
        Start-Sleep -Milliseconds 100
        $snapshot = Request 'state'
        if ($snapshot.mediaCommand.id -eq $reply.commandId -and $snapshot.mediaCommand.state -eq 'confirmed' -and $snapshot.isPlaying -eq $playing) { return $snapshot }
    }
    throw "Fixture toggle not confirmed: $($snapshot.mediaCommand.state)"
}
$data = $dir
try {
    if ($Media) {
        $env:DOTISLE_POC_MEDIA = '1'
        $env:DOTISLE_POC_SOURCE = 'island_media_fixture'
        $data = Join-Path $dir ('media-test-' + [guid]::NewGuid().ToString('N'))
        $env:DOTISLE_POC_MEDIA_DIR = $data
        $null = [IO.Directory]::CreateDirectory("$data\Lyrics")
        [IO.File]::WriteAllText("$data\Lyrics\Fixture singer - First track.lrc","[00:00.00]<00:00>First <00:04>local <00:07>line<00:09>`n[00:00]Translation`n[00:30]Outro")
        $secondLyrics = '[00:00.00]Second local line' + [char]10 + '[00:24.00]<00:24>After <00:27>seek<00:30>'
        [IO.File]::WriteAllText("$data\Lyrics\Fixture singer - Second track.lrc",$secondLyrics)
    }
    $proc = Start-Process -WindowStyle Hidden -FilePath $exe -ArgumentList "--data-dir `"$data`"" -RedirectStandardOutput "$dir\out.log" -RedirectStandardError "$dir\error.log" -PassThru
    for ($attempt=0; $attempt -lt 60; $attempt++) {
        Start-Sleep -Milliseconds 100
        $proc.Refresh()
        if ($proc.HasExited) { throw "Exited: $($proc.ExitCode)" }
        if ($proc.MainWindowHandle -ne 0) { break }
    }
    $state = Request 'state'
    if (!$Media) { $state }
    if ($state.processId -ne $proc.Id -or $state.dataDirectory -ne $data -or (!$Media -and (!$state.islandVisible -or !$state.renderFrames))) {
        throw "Invalid initial snapshot (owner=$($state.processId -eq $proc.Id), data=$($state.dataDirectory -eq $data), visible=$($state.islandVisible), frames=$($state.renderFrames))"
    }
    $null = Request 'ping'
    $window = $proc.MainWindowHandle
    if ($Media) {
        for ($attempt=0; $attempt -lt 30 -and $state.mediaMode -eq 'starting'; $attempt++) {
            Start-Sleep -Milliseconds 100
            $state = Request 'state'
        }
        if ($state.mediaMode -ne 'live' -or $state.title -or $state.isPlaying -or $state.hasCover) { throw 'Expected live backend without an active fixture' }
        $coverB = (Resolve-Path "$PSScriptRoot\..\..\Assets\LyricIsland-v3.png").Path
        $fixture = Start-Process -WindowStyle Hidden -FilePath "$dir\island_media_fixture.exe" -ArgumentList "`"$dir\Assets\DemoCover.png`" `"$coverB`"" -PassThru -RedirectStandardError "$dir\fixture.log"
        $first = Wait-Track 'First track' 'First local line'
        $cue = $first.musicPreview.lyricFrame
        if ($cue.currentTranslation -ne 'Translation' -or $cue.nextLine -ne 'Outro' -or $cue.wordEnd -le $cue.wordStart) { throw 'Enhanced LRC missing' }
        if ($first.compactSecondary -ne 'Translation') { throw 'Compact translation missing' }
        $null = Request 'update' @{key='CompactTranslation';value=$false}
        if ((Request 'state').compactSecondary) { throw 'Compact translation not disabled' }
        $null = Request 'update' @{key='CompactTranslation';value=$true}
        $null = Request 'update' @{key='AutoCompactMaxWidth';value=140}
        Start-Sleep -Milliseconds 400
        if ((Request 'state').compactTargetWidth -ne 140) { throw 'Compact text limit failed' }
        $null = Request 'update' @{key='AutoCompactMaxWidth';value=420}
        Start-Sleep -Milliseconds 200
        $measured = (Request 'state').compactTargetWidth
        if ($measured -le 140 -or $measured -ge 250) { throw "Unexpected measured width: $measured" }
        'DirectWrite measured compact width: '+$measured
        if ($first.mediaBackend -ne 'Windows GSMTC' -or $first.position -gt 8) { throw 'Unexpected backend or absolute timeline leaked into playback' }
        if ($proc.Modules.ModuleName -match '^dotisle_(music|lyrics)\.dll$') { throw 'Unexpected Rust module loaded' }
        $window = $proc.MainWindowHandle
        if (!$window) {
            $proc.Refresh()
            $window = $proc.MainWindowHandle
        }
        foreach ($id in 1,3,3) {
            if (![IslandProbe]::PostMessage($window,0x312,[IntPtr]$id,[IntPtr]::Zero)) { throw 'Hotkey dispatch failed' }
            Start-Sleep -Milliseconds 900
        }
        $progress = Request 'state'
        if (!$progress.expanded -or !$progress.islandVisible -or $progress.renderFrames -le $first.renderFrames -or $progress.position -le $first.position -or !$progress.hasCover) { throw 'Media progress or resume failed' }
        $null = Request 'update' @{key='ProgressBarGlow';value=$false}
        $null = Request 'update' @{key='WordHighlight';value=$false}
        Start-Sleep -Seconds 8
        $before = Request 'state'
        Start-Sleep -Milliseconds 1200
        $after = Request 'state'
        $submitted = $after.renderFrames - $before.renderFrames
        if (!$before.islandVisible -or !$after.islandVisible -or $after.position -le $before.position -or $submitted -lt 1 -or $submitted -gt 4) { throw "Expected low-frequency progress updates after Energy fade, got $submitted frames" }
        "Live progress after Energy fade: $submitted frames in 1.2 s"
        $null = Request 'update' @{key='WordHighlight';value=$true}
        $second = Wait-Track 'Second track' 'Second local line'
        if ($second.musicPreview.lyricFrame.currentTranslation -or $second.musicPreview.lyricFrame.wordEnd) { throw 'Stale lyric timing' }
        if ($second.coverVersion -le $first.coverVersion) { throw 'Stale cover' }
        $paused = Toggle-Fixture $false
        Start-Sleep -Milliseconds 1250
        $held = Request 'state'
        if ($held.isPlaying -or [Math]::Abs($held.position-$paused.position) -gt 0.1) { throw 'Paused playback drifted' }
        function Seek-Fixture([int]$seconds) {
            $seek = Request 'media' @{action='seek';seconds=$seconds}
            if (!$seek.pending -or !$seek.commandId) { throw 'Missing seek receipt' }
            for ($attempt=0; $attempt -lt 35; $attempt++) {
                Start-Sleep -Milliseconds 100
                $held = Request 'state'
                if ($held.mediaCommand.id -eq $seek.commandId -and $held.mediaCommand.state -eq 'confirmed' -and
                    !$held.isPlaying -and $held.position -eq $seconds) { return $held }
            }
            throw "Fixture seek to $seconds s was not confirmed while paused"
        }
        $held = Seek-Fixture 25
        $cue = $held.musicPreview.lyricFrame
        if ($held.currentLine -ne 'After seek' -or $cue.wordStart -ne 0 -or
            $cue.wordEnd -le $cue.wordStart -or [Math]::Abs($cue.wordFraction - 1.0/3) -gt 0.01) {
            throw 'Paused seek did not update the line and word timing together'
        }
        $held = Seek-Fixture 16
        if ($held.currentLine -ne 'Second local line' -or $held.musicPreview.lyricFrame.wordEnd) {
            throw 'Seeking backward retained the old word timing'
        }
        $null = Toggle-Fixture $true
        'C++ transport: pause, hold, seek forward/backward and resume on isolated publisher: OK'
        $null = [IO.Directory]::CreateDirectory("$data\Override")
        [IO.File]::WriteAllText("$data\Override\Second track.lrc",'[00:00]Custom local line')
        $null = Request 'update' @{key='LocalFolders';value=@("$data\Override")}
        $null = Wait-Track 'Second track' 'Custom local line'
        $null = Request 'update' @{key='LocalFolders';value=@()}
        $null = Wait-Track 'Second track' 'Second local line'
        $null = Request 'update' @{key='PlayerResponseMode';value='Selected'}
        for ($attempt=0; $attempt -lt 20 -and (Request 'state').sourceId; $attempt++) { Start-Sleep -Milliseconds 100 }
        $excluded = Request 'state'
        if ($excluded.sourceId -or $excluded.title -or $excluded.hasCover -or $excluded.currentLine) { throw 'Excluded player still active' }
        $null = Request 'update' @{key='SelectedSources';value=@('island_media_fixture')}
        $null = Wait-Track 'Second track' 'Second local line'
        'Live folder override, removal and session exclusion/reselect: OK'
        'Native SMTC -> C++ local lyrics, progress, resume and artwork switch: OK'
    } else {
    $previousDpi = [IslandProbe]::SetThreadDpiAwarenessContext([IntPtr](-4))
    $scale = [IslandProbe]::GetDpiForWindow($window)/96.0
    "Window scale: $scale"
    if ($Edges) { [IslandProbe]::CheckEdge($window,"$dir\tier0.png",0) }
    $wake = [Threading.EventWaitHandle]::OpenExisting("Local\DotIsle.SettingsWake.$env:LYRICISLAND_TEST_PIPE")
    $null = $wake.WaitOne(0)
    if (![IslandProbe]::PostMessage($window,0x312,[IntPtr]4,[IntPtr]::Zero)) { throw 'Dual hotkey failed' }
    if (!$wake.WaitOne(1500)) { throw 'Missing wake event' }
    Start-Sleep -Milliseconds 900
    if ($Edges) {
        [IslandProbe]::CheckEdge($window,"$dir\tier1.png",1)
        $null = Request 'notificationPreview' @{}
        Start-Sleep -Milliseconds 900
        [IslandProbe]::CheckEdge($window,"$dir\tier2.png",2)
        for ($wait=0; $wait -lt 35 -and (Request 'state').notificationVisible; $wait++) { Start-Sleep -Milliseconds 150 }
        Start-Sleep -Milliseconds 400
    }
    Pointer 0x201 210 21
    Pointer 0x202 210 21
    Start-Sleep -Milliseconds 900
    $state = Request 'state'
    if (!$state.expanded) { throw 'Single click did not expand directly to 404x168' }
    if ($Edges) { [IslandProbe]::CheckEdge($window,"$dir\tier3.png",3) }
    Pointer 0x201 210 21
    Pointer 0x202 210 21
    Start-Sleep -Milliseconds 900
    if ((Request 'state').expanded) { throw 'Second click did not collapse directly' }
    foreach ($id in 1,2,3,3) {
        if (![IslandProbe]::PostMessage($window,0x312,[IntPtr]$id,[IntPtr]::Zero)) { throw 'Hotkey dispatch failed' }
        if (!$wake.WaitOne(1500)) { throw 'Missing wake event' }
        Start-Sleep -Milliseconds 900
        $state = Request 'state'
        "action=$id tierL=$($state.expanded) visible=$($state.islandVisible) generation=$($state.rendererGeneration) frames=$($state.renderFrames)"
        if ($id -eq 1 -and !$state.expanded) { throw 'Single F7 expansion failed' }
        if ($id -eq 2 -and !$state.expanded) { throw 'Expansion lost on track switch' }
        if ($id -eq 3 -and $state.rendererGeneration -eq 1 -and $state.islandVisible) { throw 'Suspend failed' }
    }
    if (!$state.islandVisible -or $state.rendererGeneration -lt 2) { throw 'Resume failed' }
    foreach ($center in 45,202,359,123.5,280.5) {
        Pointer 0x201 $center 128
        Pointer 0x202 $center 128
        Start-Sleep -Milliseconds 90
        $state = Request 'state'
        if (!$state.expanded) { throw "Button $center collapsed the island" }
        if ($center -eq 45 -and !$state.pocLiked) { throw 'Like failed' }
        if ($center -eq 202 -and $state.isPlaying) { throw 'Pause failed' }
        if ($center -eq 359 -and !$state.pocMuted) { throw 'Mute failed' }
        if ($center -eq 123.5 -and $state.title -ne 'Afterglow') { throw 'Previous failed' }
        if ($center -eq 280.5 -and $state.title -ne 'Nightfall') { throw 'Next failed' }
    }
    Pointer 0x201 63 84
    Pointer 0x200 160 84
    Pointer 0x202 202 84
    Start-Sleep -Milliseconds 100
    if ((Request 'state').position -ne 108) { throw 'Seek failed' }
    'Five controls, seek and wake event: OK'
    $draft = (Request 'state').settings.MusicCustomLayout
    $draft.enabled = $true
    $draft | Add-Member -NotePropertyName elements -NotePropertyValue @(@{element=36;x=145;y=101},@{element=6;x=90;y=70;width=200}) -Force
    $null = Request 'update' @{key='MusicCustomLayout';value=$draft}
    Start-Sleep -Milliseconds 200
    Pointer 0x201 172 128
    Pointer 0x202 172 128
    Start-Sleep -Milliseconds 150
    if (!(Request 'state').isPlaying) { throw 'Custom play target failed' }
    Pointer 0x201 172 128
    Pointer 0x202 172 128
    Pointer 0x201 192 84
    Pointer 0x202 192 84
    Start-Sleep -Milliseconds 150
    $state = Request 'state'
    if ($state.isPlaying -or [Math]::Abs($state.position-108) -gt 1) { throw 'Custom seek target failed' }
    $draft.enabled = $false
    $null = Request 'update' @{key='MusicCustomLayout';value=$draft}
    'Custom layout play and seek hit tests: OK'
    if ($Idle) {
        Start-Sleep -Seconds 9
        $stable = $false
        for ($sample=0; $sample -lt 4; $sample++) {
            $before = Request 'state'
            Start-Sleep -Seconds 2
            $after = Request 'state'
            if (!$before.islandVisible -or !$after.islandVisible -or $before.rendererGeneration -ne $after.rendererGeneration) { continue }
            if ($before.renderFrames -ne $after.renderFrames) { throw 'Idle still rendering' }
            $stable = $true
            break
        }
        if (!$stable) { throw 'No stable visible window for idle verification' }
        'Idle: no new frames in 2 seconds'
    }
    $null = Request 'update' @{key='FocusPauseOnLock';value=$true}
    $clock = Request 'timerCreate' @{mode='pomodoro';focus=30;rest=10;rounds=2}
    Start-Sleep -Milliseconds 850
    Pointer 0x201 195 135
    Pointer 0x202 195 135
    Start-Sleep -Milliseconds 200
    $pausedTimer = (Request 'state').timers[0]
    if ($pausedTimer.running -or $pausedTimer.revision -ne 2 -or $pausedTimer.id -ne $clock.id) { throw 'Pause button failed' }
    Pointer 0x201 195 135
    Pointer 0x202 195 135
    Start-Sleep -Milliseconds 200
    if (!(Request 'state').timers[0].running) { throw 'Resume button failed' }
    if (![IslandProbe]::PostMessage($window,0x2B1,[IntPtr]7,[IntPtr]::Zero)) { throw 'Lock message failed' }
    Start-Sleep -Milliseconds 350
    $locked = Request 'state'
    if (!$locked.sessionLocked -or $locked.timers[0].running -or !$locked.focusResume -or $locked.islandVisible) { throw 'Lock pause failed' }
    if (![IslandProbe]::PostMessage($window,0x2B1,[IntPtr]8,[IntPtr]::Zero)) { throw 'Unlock message failed' }
    Start-Sleep -Milliseconds 350
    $null = Request 'focusResume' @{ids=@($clock.id);generation=$locked.focusResume.generation}
    $resumed = Request 'state'
    if (!$resumed.timers[0].running -or $resumed.sessionLocked -or !$resumed.islandVisible) { throw 'Focus resume failed' }
    Pointer 0x201 228 45
    Pointer 0x200 155 45
    Pointer 0x202 155 45
    Start-Sleep -Milliseconds 250
    if ((Request 'state').activeComponent -ne 'music') { throw 'Swipe to music failed' }
    if (![IslandProbe]::PostMessage($window,0x312,[IntPtr]1,[IntPtr]::Zero)) { throw 'Collapse failed' }
    Start-Sleep -Milliseconds 950
    foreach ($expected in @("timer:$($clock.id)",'music')) {
        Pointer 0x201 375 21
        Pointer 0x202 375 21
        Start-Sleep -Milliseconds 250
        if ((Request 'state').activeComponent -ne $expected) { throw "Satellite did not select $expected" }
    }
    'Separated satellite: music -> timer -> music OK'
    $null = Request 'update' @{key='ClickAnywhereExpand';value=$false}
    Start-Sleep -Milliseconds 100
    Pointer 0x201 210 21
    Pointer 0x202 210 21
    Start-Sleep -Milliseconds 350
    if ((Request 'state').expanded) { throw 'Disabled body click expanded the island' }
    Pointer 0x201 83 21
    Pointer 0x202 83 21
    Start-Sleep -Milliseconds 950
    if (!(Request 'state').expanded) { throw 'Single cover click did not expand directly' }
    'Disabled body click and single cover click expand: OK'
    $null = Request 'update' @{key='Floating';value=$true}
    Start-Sleep -Milliseconds 200
    Pointer 0x201 210 42
    Pointer 0x200 210 88
    Pointer 0x202 210 42
    Start-Sleep -Milliseconds 250
    $moved = Request 'state'
    if (!$moved.settings.Display -or $moved.settings.TopFraction -le 0.015) { throw 'Floating position was not remembered' }
    $null = Request 'resetAppearance'
    'Activity swipe and floating drag: OK'
    $null = Request 'timerAction' @{id=$clock.id;action='delete'}
    'Timer card buttons and simulated session lock/unlock: OK'
    }
    if ($GoClient) {
        & $probe $proc.Id $data
        if ($LASTEXITCODE) { throw 'Go client failed' }
    } else { $null = Request 'exit' }
    if (!$proc.WaitForExit(3000) -or $proc.ExitCode) { throw 'Exit failed' }
    'PASS'
} finally {
    if ($previousDpi) { $null = [IslandProbe]::SetThreadDpiAwarenessContext($previousDpi) }
    if ($wake) { $wake.Dispose() }
    $env:LYRICISLAND_TEST_PIPE = $old
    $env:DOTISLE_POC_CAPTURE = $oldCapture
    $env:DOTISLE_POC_MEDIA = $oldMedia
    $env:DOTISLE_POC_SOURCE = $oldSource
    $env:DOTISLE_POC_MEDIA_DIR = $oldData
    if ($fixture -and !$fixture.HasExited) { $fixture.Kill() }
    if ($proc -and !$proc.HasExited) { $proc.Kill() }
    Get-Content "$dir\out.log", "$dir\error.log"
}
