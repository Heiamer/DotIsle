#requires -Version 5.1
Set-StrictMode -Version Latest

$script:DotIsleVersion = '6.0.3'
$script:DotIsleCommandGroups = [ordered]@{
    island        = @('toggleVisibility', 'expand', 'collapse', 'islandSelect', 'islandCycle', 'dismissNotice', 'islandPreview', 'updatePersistent', 'gesturePractice', 'identifyMonitors')
    media         = @('media', 'favorite', 'neteaseEnableSilent', 'playbackProgressPreview')
    timers        = @('timerCreate', 'timerAction', 'timerWorkflowEdit', 'workflowTemplateSave', 'workflowTemplateDelete', 'focusResume', 'focusResumeDismiss')
    todos         = @('todos', 'todoSave', 'todoRestore', 'todoComplete', 'todoDelete', 'todoSnooze', 'quickReminderPreview', 'quickReminderCommit')
    notifications = @('toggleNotifications', 'notificationPreview', 'notificationSourceIcon', 'historyClear', 'historyOpen', 'soundPreview', 'deviceSoundPreview', 'devicePreview', 'osdPreview', 'soundSelect', 'resetBuiltinSounds', 'appRuleSave', 'appRuleAction', 'appRuleClearUsage', 'foregroundInfo', 'imConfigure', 'imRefresh', 'imFocus', 'imDismiss')
    system        = @('toggleMicMute', 'widgetVolume', 'weatherSetCity', 'weatherLocate', 'weatherRefresh', 'collectLogs', 'synchronize', 'clearError', 'usbList', 'usbEject', 'usbOpen', 'systemToggleStatus', 'systemToggle', 'audioOutputList', 'audioOutputSwitch', 'bluetoothDeviceList', 'bluetoothDeviceControl')
    settings      = @('settings', 'settingsFocus', 'update', 'reloadSettings', 'resetMotion', 'resetAppearance', 'resetSettingsColors', 'toggleAutoStart', 'hotkeyStatus', 'hotkeyUpdate', 'hotkeyReset')
    extensions    = @('extensionSetEnabled', 'reminderPluginConfigure', 'hydrationRecord', 'aiQuotaConfigure', 'aiQuotaRefresh', 'aiQuotaSourceAdd', 'aiQuotaSourceRemove', 'aiQuotaSourceTrigger', 'aiSessionConfigure', 'aiSessionRefresh', 'aiSessionRespond', 'aiSessionFocus', 'aiSessionInstallHook', 'calendarConfigure', 'calendarRefresh', 'calendarSourceAdd', 'calendarSourceRemove', 'calendarTestSource', 'calendarOpenMeeting', 'mailNotify', 'pluginCardsRefresh', 'pluginInstall', 'pluginEnable', 'pluginRemove', 'pluginActionInvoke')
    widgets       = @('widgetAdd', 'widgetUpdate', 'widgetRemove', 'widgetLaunch', 'widgetPeekToggle', 'overviewWidgetSet', 'overviewWidgetRemove')
    productivity  = @('shelfAdd', 'shelfRemove', 'shelfClear', 'shelfOpen', 'shelfReveal', 'shelfDragOut', 'shelfCopyToClipboard', 'shelfPruneMissing', 'shelfPruneExpired', 'shelfPin', 'clipboardCapture', 'clipboardSearch', 'clipboardCopy', 'clipboardPaste', 'clipboardDragOut', 'clipboardPin', 'clipboardRemove', 'clipboardClear', 'inboxMarkRead', 'inboxMarkAllRead', 'inboxRemove', 'inboxClear', 'inboxAction', 'inboxRefresh')
    updates       = @('updateChannel', 'updateSource', 'updateCheck', 'updateDownload', 'updateCancel', 'updateReview', 'updateInstall', 'updateSkip', 'updateUnskip')
    modules       = @('moduleRefresh', 'moduleStage', 'moduleApply', 'moduleCancel', 'moduleRollback')
}

# ---------------------------------------------------------------------------
# 私有辅助函数
# ---------------------------------------------------------------------------

function Assert-DotIsleLoopbackBaseUrl {
    param([string]$BaseUrl)
    if ([string]::IsNullOrWhiteSpace($BaseUrl)) {
        throw '无效的 baseUrl：必须为 http://127.0.0.1:<1-65535>'
    }
    $trimmed = $BaseUrl.Trim()
    $uri = $null
    if (-not [System.Uri]::TryCreate($trimmed, [System.UriKind]::Absolute, [ref]$uri)) {
        throw "无效的 baseUrl: $trimmed"
    }
    if ($uri.Scheme -cne 'http') {
        throw "不安全的 baseUrl 协议 $($uri.Scheme)：仅允许 http://127.0.0.1:<1-65535>"
    }
    if (-not [string]::IsNullOrEmpty($uri.UserInfo) -or $trimmed.Contains('@')) {
        throw '不安全的 baseUrl：禁止包含用户名或密码凭据'
    }
    if ($uri.Host -cne '127.0.0.1') {
        throw "不安全的 baseUrl 主机 $($uri.Host)：仅允许 127.0.0.1 本机回环地址"
    }
    if ($uri.Query -or $uri.Fragment -or ($uri.AbsolutePath -ne '' -and $uri.AbsolutePath -ne '/')) {
        throw '无效的 baseUrl：禁止包含路径、查询参数或片段'
    }
    if ($trimmed -notmatch '^http://127\.0\.0\.1:([1-9]\d{0,4})/?$') {
        throw '无效的 baseUrl：必须严格符合 http://127.0.0.1:<1-65535>'
    }
    $port = [int]$Matches[1]
    if ($port -lt 1 -or $port -gt 65535) {
        throw "无效的 baseUrl 端口 ${port}：有效范围为 1..65535"
    }
    return "http://127.0.0.1:$port"
}

function Get-DotIsleEndpoint {
    param([string]$DataDir, [switch]$Portable)
    $candidates = New-Object System.Collections.Generic.List[string]
    if ($DataDir) { $candidates.Add((Join-Path $DataDir 'api-endpoint.json')) }
    if ($env:DOTISLE_DATA) { $candidates.Add((Join-Path $env:DOTISLE_DATA 'api-endpoint.json')) }
    if ($env:APPDATA) { $candidates.Add((Join-Path $env:APPDATA 'DotIsle\V3\api-endpoint.json')) }
    if ($Portable) { $candidates.Add((Join-Path (Get-Location).Path 'Data\api-endpoint.json')) }
    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath $candidate -PathType Leaf) {
            $endpoint = Get-Content -LiteralPath $candidate -Raw -Encoding UTF8 | ConvertFrom-Json
            if ([int]$endpoint.apiVersion -ne 1) { throw "不支持的 API 版本: $($endpoint.apiVersion)" }
            $endpoint.baseUrl = Assert-DotIsleLoopbackBaseUrl -BaseUrl ([string]$endpoint.baseUrl)
            return $endpoint
        }
    }
    throw '未找到 api-endpoint.json；请确认点屿已启动，或用 -DataDir 指定数据目录（便携版请显式传入 -Portable）。'
}

function Invoke-DotIsleRequest {
    param(
        [Parameter(Mandatory)][string]$Method,
        [Parameter(Mandatory)][string]$Path,
        [object]$Body,
        [bool]$HasBody = $false,
        [string]$DataDir,
        [switch]$Portable
    )
    for ($attempt = 0; $attempt -lt 2; $attempt++) {
        $endpoint = Get-DotIsleEndpoint -DataDir $DataDir -Portable:$Portable
        $baseUrl = Assert-DotIsleLoopbackBaseUrl -BaseUrl ([string]$endpoint.baseUrl)
        $headers = @{ Authorization = "Bearer $($endpoint.token)" }
        $uri = "$baseUrl$Path"
        try {
            if ($HasBody) {
                if ($null -eq $Body) { $json = 'null' } else { $json = ConvertTo-Json -InputObject $Body -Depth 8 -Compress }
                $bytes = [System.Text.Encoding]::UTF8.GetBytes($json)
                return Invoke-RestMethod -Uri $uri -Method $Method -Headers $headers -ContentType 'application/json; charset=utf-8' -Body $bytes -MaximumRedirection 0 -ErrorAction Stop
            }
            return Invoke-RestMethod -Uri $uri -Method $Method -Headers $headers -MaximumRedirection 0 -ErrorAction Stop
        } catch {
            $status = 0
            $message = $_.Exception.Message
            $response = $null
            if ($_.Exception.PSObject.Properties['Response']) { $response = $_.Exception.Response }
            if ($response) {
                try { $status = [int]$response.StatusCode } catch { $status = 0 }
            }
            $detail = $null
            if ($_.PSObject.Properties['ErrorDetails'] -and $_.ErrorDetails -and $_.ErrorDetails.Message) { $detail = $_.ErrorDetails.Message }
            if (-not $detail -and $response) {
                $stream = $null
                $reader = $null
                try {
                    $stream = $response.GetResponseStream()
                    if ($stream) {
                        $reader = New-Object System.IO.StreamReader($stream, [System.Text.Encoding]::UTF8)
                        $detail = $reader.ReadToEnd()
                    }
                } catch { } finally {
                    if ($reader) { $reader.Dispose() }
                    if ($stream) { $stream.Dispose() }
                }
            }
            if ($response -is [System.IDisposable]) {
                try { $response.Dispose() } catch { }
            }
            if ($detail) {
                try {
                    $payload = $detail | ConvertFrom-Json
                    if ($payload.error) { $message = [string]$payload.error }
                } catch { }
            }
            if ($status -eq 403 -and $attempt -eq 0) { continue }
            if ($status -gt 0) { $message = "HTTP ${status}: $message" }
            throw $message
        }
    }
}

function Invoke-DotIsleCommand {
    param(
        [Parameter(Mandatory)][string]$Name,
        [object]$Body,
        [string]$DataDir,
        [switch]$Portable
    )
    Invoke-DotIsleRequest -Method Post -Path "/api/v1/commands/$([uri]::EscapeDataString($Name))" -Body $Body -HasBody $true -DataDir $DataDir -Portable:$Portable
}

function New-DotIslePayload {
    param([System.Collections.IDictionary]$Fields)
    $result = [ordered]@{}
    foreach ($key in $Fields.Keys) {
        if ($null -ne $Fields[$key]) { $result[$key] = $Fields[$key] }
    }
    return $result
}

function Assert-DotIsleId {
    param([string]$Id)
    if ($Id -notmatch '^[a-z0-9][a-z0-9.-]{0,62}[a-z0-9]$|^[a-z0-9]$' -or $Id.Contains('..')) {
        throw 'Id 需为 1-64 个小写字母、数字、点或连字符，且首尾不能是点，内部不能有连续两个点。'
    }
}

# ---------------------------------------------------------------------------
# 通用端点
# ---------------------------------------------------------------------------

function DotIsle-GetCapabilities {
    <# .SYNOPSIS 获取 API 版本、公开命令、展示限制与内置图标列表。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleRequest -Method Get -Path '/api/v1/capabilities' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-GetCommands {
    <# .SYNOPSIS 返回按分组排列的全部公开功能命令。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    $capabilities = Invoke-DotIsleRequest -Method Get -Path '/api/v1/capabilities' -DataDir $DataDir -Portable:$Portable
    if ($capabilities.PSObject.Properties['commands'] -and $capabilities.commands) { return $capabilities.commands }
    return $script:DotIsleCommandGroups
}

function DotIsle-GetStatus {
    <# .SYNOPSIS 获取当前展示条目、选中组件与灵动岛可见性。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleRequest -Method Get -Path '/api/v1/status' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-GetState {
    <# .SYNOPSIS 获取原生状态快照（设置、活动、媒体、计时器、待办、扩展、apiDisplayActions 等）。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleRequest -Method Get -Path '/api/v1/state' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-InvokeCommand {
    <# .SYNOPSIS 调用任意公开功能命令；完整列表见 DotIsle-GetCommands。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory, Position = 0)][string]$Name,
        [Parameter(Position = 1)][object]$Value,
        [string]$DataDir, [switch]$Portable
    )
    $body = $null
    if ($PSBoundParameters.ContainsKey('Value')) { $body = $Value }
    Invoke-DotIsleCommand -Name $Name -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-WaitState {
    <# .SYNOPSIS 轮询状态快照直到脚本块返回真，超时返回 $null。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][scriptblock]$Predicate,
        [double]$TimeoutSeconds = 20,
        [ValidateRange(50, 10000)][int]$IntervalMilliseconds = 250,
        [string]$DataDir, [switch]$Portable
    )
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    while ($true) {
        $state = Invoke-DotIsleRequest -Method Get -Path '/api/v1/state' -DataDir $DataDir -Portable:$Portable
        if (& $Predicate $state) { return $state }
        if ([DateTime]::UtcNow -ge $deadline) { return $null }
        Start-Sleep -Milliseconds $IntervalMilliseconds
    }
}

# ---------------------------------------------------------------------------
# 展示条目
# ---------------------------------------------------------------------------

function DotIsle-PushMsg {
    <# .SYNOPSIS 在点屿上新增或更新一条展示信息（图标、进度条、可点击链接、交互选项）。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory, Position = 0)][string]$Title,
        [Parameter(Position = 1)][string]$Detail,
        [string]$Id = 'sdk.powershell',
        [ValidateRange(1, 3600)][int]$TtlSeconds = 15,
        [string]$Icon,
        [double]$Progress,
        [switch]$Indeterminate,
        [string]$Link,
        [string[]]$Options,
        [switch]$NoActivate,
        [string]$DataDir, [switch]$Portable
    )
    Assert-DotIsleId $Id
    if ([string]::IsNullOrWhiteSpace($Title) -or $Title.Length -gt 80) { throw 'Title 必填且不超过 80 个字符。' }
    $body = [ordered]@{ id = $Id; title = $Title; ttlSeconds = $TtlSeconds; activate = (-not $NoActivate) }
    if ($PSBoundParameters.ContainsKey('Detail')) {
        if ($Detail.Length -gt 160) { throw 'Detail 不超过 160 个字符。' }
        $body.detail = $Detail
    }
    if ($PSBoundParameters.ContainsKey('Icon')) { $body.icon = $Icon }
    if ($Indeterminate) {
        $body.indeterminate = $true
    } elseif ($PSBoundParameters.ContainsKey('Progress')) {
        if ($Progress -lt 0 -or $Progress -gt 1) { throw 'Progress 需要在 0 到 1 之间。' }
        $body.progress = $Progress
    }
    if ($PSBoundParameters.ContainsKey('Link')) { $body.link = $Link }
    if ($PSBoundParameters.ContainsKey('Options')) {
        $labels = @($Options | ForEach-Object { ([string]$_).Trim() })
        if ($labels.Count -lt 1 -or $labels.Count -gt 4) { throw 'Options 需要 1 到 4 个按钮文案。' }
        foreach ($label in $labels) {
            if (-not $label -or $label.Length -gt 24) { throw '每个选项不能为空且不超过 24 个字符。' }
        }
        $body.options = $labels
    }
    Invoke-DotIsleRequest -Method Post -Path '/api/v1/display' -Body $body -HasBody $true -DataDir $DataDir -Portable:$Portable
}

function DotIsle-RemoveMsg {
    <# .SYNOPSIS 移除一条展示信息。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory, Position = 0)][string]$Id,
        [string]$DataDir, [switch]$Portable
    )
    Assert-DotIsleId $Id
    Invoke-DotIsleRequest -Method Delete -Path "/api/v1/display/$([uri]::EscapeDataString($Id))" -DataDir $DataDir -Portable:$Portable
}

function DotIsle-WaitAction {
    <# .SYNOPSIS 等待用户点击展示条目的选项按钮，返回 { sequence, id, index, option }，超时返回 $null。 #>
    [CmdletBinding()]
    param(
        [string]$Id,
        [long]$AfterSequence = 0,
        [double]$TimeoutSeconds = 20,
        [ValidateRange(50, 10000)][int]$IntervalMilliseconds = 250,
        [string]$DataDir, [switch]$Portable
    )
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    while ($true) {
        $state = Invoke-DotIsleRequest -Method Get -Path '/api/v1/state' -DataDir $DataDir -Portable:$Portable
        if ($state.PSObject.Properties['apiDisplayActions'] -and $state.apiDisplayActions) {
            foreach ($action in @($state.apiDisplayActions)) {
                if ([long]$action.sequence -le $AfterSequence) { continue }
                if ($Id -and $action.id -ne $Id) { continue }
                return $action
            }
        }
        if ([DateTime]::UtcNow -ge $deadline) { return $null }
        Start-Sleep -Milliseconds $IntervalMilliseconds
    }
}

# ---------------------------------------------------------------------------
# 灵动岛
# ---------------------------------------------------------------------------

function DotIsle-SetIslandState {
    <# .SYNOPSIS 切换灵动岛形态：Expanded / Collapsed / Toggle。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory, Position = 0)][ValidateSet('Expanded', 'Collapsed', 'Toggle', 'Visible', 'Hidden')][string]$State,
        [string]$DataDir, [switch]$Portable
    )
    $name = switch ($State) {
        'Expanded' { 'expand' }
        'Collapsed' { 'collapse' }
        default { 'toggleVisibility' }
    }
    Invoke-DotIsleCommand -Name $name -DataDir $DataDir -Portable:$Portable
}

function DotIsle-ExpandIsland {
    <# .SYNOPSIS 展开灵动岛。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'expand' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SelectIslandComponent {
    <# .SYNOPSIS 选中活动组件，例如 music、todos、api:example.build。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory, Position = 0)][string]$Id,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'islandSelect' -Body $Id -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SwitchIslandComponent {
    <# .SYNOPSIS 向前或向后（-Backward）切换活动组件。 #>
    [CmdletBinding()]
    param([switch]$Backward, [string]$DataDir, [switch]$Portable)
    $step = 1
    if ($Backward) { $step = -1 }
    Invoke-DotIsleCommand -Name 'islandCycle' -Body $step -DataDir $DataDir -Portable:$Portable
}

function DotIsle-ClearIslandNotice {
    <# .SYNOPSIS 关闭当前通知/提示。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'dismissNotice' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-ShowIslandPreview {
    <# .SYNOPSIS 生成灵动岛预览图（返回 png 等字段）。-Options 可传 mini、gap、mode、radius、dual。 #>
    [CmdletBinding()]
    param([hashtable]$Options = @{}, [string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'islandPreview' -Body $Options -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SetPersistentConfig {
    <# .SYNOPSIS 保存常驻模式配置；-Config 为 persistent 对象或已包含 persistent 键的完整请求。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][hashtable]$Config,
        [string]$DataDir, [switch]$Portable
    )
    if ($Config.ContainsKey('persistent')) { $body = $Config } else { $body = @{ persistent = $Config } }
    Invoke-DotIsleCommand -Name 'updatePersistent' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-InvokeGesturePractice {
    <# .SYNOPSIS 控制手势教程会话。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [Parameter(Mandatory)][ValidateSet('start', 'finish', 'skip', 'cancel')][string]$Action,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'gesturePractice' -Body @{ id = $Id; action = $Action.ToLowerInvariant() } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-ShowMonitorIdentify {
    <# .SYNOPSIS 在各显示器顶部短暂显示屏幕编号标识（约 2 秒后自动隐藏）。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'identifyMonitors' -DataDir $DataDir -Portable:$Portable
}

# ---------------------------------------------------------------------------
# 媒体
# ---------------------------------------------------------------------------

function DotIsle-InvokeMediaAction {
    <# .SYNOPSIS 媒体控制：Toggle / Next / Previous / Seek（需 -Seconds）/ Repeat / Shuffle / CycleSession。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][ValidateSet('Toggle', 'Next', 'Previous', 'Seek', 'Repeat', 'Shuffle', 'CycleSession')][string]$Action,
        [double]$Seconds,
        [string]$DataDir, [switch]$Portable
    )
    $actionMap = @{
        toggle       = 'toggle'
        next         = 'next'
        previous     = 'previous'
        seek         = 'seek'
        repeat       = 'repeat'
        shuffle      = 'shuffle'
        cyclesession = 'cycleSession'
    }
    $name = $actionMap[$Action.ToLowerInvariant()]
    $body = [ordered]@{ action = $name }
    if ($PSBoundParameters.ContainsKey('Seconds')) { $body.seconds = $Seconds }
    if ($name -eq 'seek' -and -not $PSBoundParameters.ContainsKey('Seconds')) { throw 'Seek 需要 -Seconds。' }
    Invoke-DotIsleCommand -Name 'media' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-AddFavoriteTrack {
    <# .SYNOPSIS 收藏当前播放的网易云音乐曲目；-NoInvoke 只读取信息不调用客户端。 #>
    [CmdletBinding()]
    param([switch]$NoInvoke, [string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'favorite' -Body @{ invoke = (-not $NoInvoke) } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-EnableNeteaseSilent {
    <# .SYNOPSIS 查询/提示网易云静默进度同步的启动要求。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'neteaseEnableSilent' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-ShowPlaybackPreview {
    <# .SYNOPSIS 生成播放进度条预览图。-Options 可传 width、ink、rail、animate、bar、thumb、thumbOn、spin、glow。 #>
    [CmdletBinding()]
    param([hashtable]$Options = @{}, [string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'playbackProgressPreview' -Body $Options -DataDir $DataDir -Portable:$Portable
}

# ---------------------------------------------------------------------------
# 计时器 / 专注 / 流程
# ---------------------------------------------------------------------------

function DotIsle-NewTimer {
    <# .SYNOPSIS 创建倒计时、番茄钟、秒表或流程计时器。 #>
    [CmdletBinding()]
    param(
        [ValidateSet('countdown', 'pomodoro', 'stopwatch', 'workflow')][string]$Mode = 'countdown',
        [string]$Name,
        [int]$Duration,
        [int]$Focus,
        [int]$Rest,
        [int]$Rounds,
        [switch]$StartPaused,
        [string]$TodoId,
        [object[]]$Stages,
        [string]$TemplateId,
        [switch]$CountUp,
        [hashtable]$Options = @{},
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{ mode = $Mode.ToLowerInvariant() }
    if ($PSBoundParameters.ContainsKey('Name')) { $body.name = $Name }
    if ($PSBoundParameters.ContainsKey('Duration')) { $body.duration = $Duration }
    if ($PSBoundParameters.ContainsKey('Focus')) { $body.focus = $Focus }
    if ($PSBoundParameters.ContainsKey('Rest')) { $body.rest = $Rest }
    if ($PSBoundParameters.ContainsKey('Rounds')) { $body.rounds = $Rounds }
    if ($StartPaused) { $body.startPaused = $true }
    if ($PSBoundParameters.ContainsKey('TodoId')) { $body.todoId = $TodoId }
    if ($PSBoundParameters.ContainsKey('Stages')) { $body.stages = @($Stages) }
    if ($PSBoundParameters.ContainsKey('TemplateId')) { $body.templateId = $TemplateId }
    if ($PSBoundParameters.ContainsKey('CountUp')) { $body.countUp = [bool]$CountUp }
    foreach ($key in $Options.Keys) { $body[$key] = $Options[$key] }
    Invoke-DotIsleCommand -Name 'timerCreate' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-InvokeTimerAction {
    <# .SYNOPSIS 操作计时器：resume / pause / toggle / reset / restart / delete / lap / skip / end / extend5 / next / direction。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [Parameter(Mandatory)][string]$Action,
        [double]$Revision,
        [switch]$CountUp,
        [hashtable]$Options = @{},
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{ id = $Id; action = $Action }
    if ($PSBoundParameters.ContainsKey('Revision')) { $body.revision = $Revision }
    if ($PSBoundParameters.ContainsKey('CountUp')) { $body.countUp = [bool]$CountUp }
    foreach ($key in $Options.Keys) { $body[$key] = $Options[$key] }
    Invoke-DotIsleCommand -Name 'timerAction' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-EditTimerWorkflow {
    <# .SYNOPSIS 编辑流程计时器的阶段列表。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [Parameter(Mandatory)][object[]]$Stages,
        [double]$Revision,
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{ id = $Id; stages = @($Stages) }
    if ($PSBoundParameters.ContainsKey('Revision')) { $body.revision = $Revision }
    Invoke-DotIsleCommand -Name 'timerWorkflowEdit' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SaveWorkflowTemplate {
    <# .SYNOPSIS 保存流程模板。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Name,
        [Parameter(Mandatory)][object[]]$Stages,
        [string]$Id,
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{ name = $Name; stages = @($Stages) }
    if ($PSBoundParameters.ContainsKey('Id')) { $body.id = $Id }
    Invoke-DotIsleCommand -Name 'workflowTemplateSave' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-RemoveWorkflowTemplate {
    <# .SYNOPSIS 删除流程模板。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'workflowTemplateDelete' -Body @{ id = $Id } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-ResumeFocus {
    <# .SYNOPSIS 恢复锁屏时暂停的专注计时；省略参数时读取 state.focusResume。 #>
    [CmdletBinding()]
    param(
        [long]$Generation,
        [string[]]$Ids,
        [string]$DataDir, [switch]$Portable
    )
    $hasGeneration = $PSBoundParameters.ContainsKey('Generation')
    $hasIds = $PSBoundParameters.ContainsKey('Ids')
    if ($hasGeneration -and $hasIds) {
        $resumeGeneration = $Generation
        $resumeIds = @($Ids)
    } else {
        $state = Invoke-DotIsleRequest -Method Get -Path '/api/v1/state' -DataDir $DataDir -Portable:$Portable
        if (-not ($state.PSObject.Properties['focusResume']) -or -not $state.focusResume) { throw '当前没有待恢复的专注计时。' }
        $pending = $state.focusResume
        $resumeGeneration = $pending.generation
        if ($hasGeneration) { $resumeGeneration = $Generation }
        $resumeIds = @($pending.ids)
        if ($hasIds) { $resumeIds = @($Ids) }
    }
    $body = [ordered]@{ generation = $resumeGeneration; ids = [string[]]$resumeIds }
    Invoke-DotIsleCommand -Name 'focusResume' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-DismissFocusResume {
    <# .SYNOPSIS 忽略待恢复的专注计时提示。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'focusResumeDismiss' -DataDir $DataDir -Portable:$Portable
}

# ---------------------------------------------------------------------------
# 待办与快速提醒
# ---------------------------------------------------------------------------

function DotIsle-GetTodos {
    <# .SYNOPSIS 获取待办列表与今日日期。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'todos' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SaveTodo {
    <# .SYNOPSIS 新增或更新待办；-Date 为 YYYY-MM-DD，-Time 为 HH:MM。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Title,
        [string]$Id,
        [string]$Content,
        [string]$Date,
        [string]$Time,
        [switch]$Daily,
        [string]$Color,
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{ id = $(if ($PSBoundParameters.ContainsKey('Id')) { $Id } else { '' }); title = $Title }
    if ($PSBoundParameters.ContainsKey('Content')) { $body.content = $Content }
    if ($PSBoundParameters.ContainsKey('Date')) { $body.date = $Date }
    if ($PSBoundParameters.ContainsKey('Time')) { $body.time = $Time }
    if ($PSBoundParameters.ContainsKey('Daily')) { $body.daily = [bool]$Daily }
    if ($PSBoundParameters.ContainsKey('Color')) { $body.color = $Color }
    Invoke-DotIsleCommand -Name 'todoSave' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-RestoreTodo {
    <# .SYNOPSIS 恢复一条完整待办对象（需含 id、title 等字段）。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][hashtable]$Todo,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'todoRestore' -Body $Todo -DataDir $DataDir -Portable:$Portable
}

function DotIsle-CompleteTodo {
    <# .SYNOPSIS 标记待办完成；-NotCompleted 恢复为未完成。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [switch]$NotCompleted,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'todoComplete' -Body @{ id = $Id; completed = (-not $NotCompleted) } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-RemoveTodo {
    <# .SYNOPSIS 删除待办。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'todoDelete' -Body @{ id = $Id } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-InvokeTodoSnooze {
    <# .SYNOPSIS 推迟待办提醒 10 或 60 分钟。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [ValidateSet(10, 60)][int]$Minutes = 10,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'todoSnooze' -Body @{ id = $Id; minutes = $Minutes } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-TestQuickReminder {
    <# .SYNOPSIS 解析快速提醒文本（如“10分钟后 喝水”）并返回预览令牌。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Text,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'quickReminderPreview' -Body @{ text = $Text } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SaveQuickReminder {
    <# .SYNOPSIS 提交快速提醒预览；-ClientRequestId 用于幂等去重，默认使用令牌。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Token,
        [string]$ClientRequestId,
        [string]$DataDir, [switch]$Portable
    )
    $request = $Token
    if ($PSBoundParameters.ContainsKey('ClientRequestId')) { $request = $ClientRequestId }
    Invoke-DotIsleCommand -Name 'quickReminderCommit' -Body @{ previewToken = $Token; clientRequestId = $request } -DataDir $DataDir -Portable:$Portable
}

# ---------------------------------------------------------------------------
# 通知、提示与音效
# ---------------------------------------------------------------------------

function DotIsle-SwitchNotificationPause {
    <# .SYNOPSIS 切换通知暂停状态。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'toggleNotifications' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-ShowNotificationPreview {
    <# .SYNOPSIS 显示一条模拟通知。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'notificationPreview' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-GetNotificationSourceIcon {
    <# .SYNOPSIS 提取通知来源应用的 32px 图标（base64 PNG）。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$AppId,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'notificationSourceIcon' -Body @{ appId = $AppId } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-ClearNotificationHistory {
    <# .SYNOPSIS 清除通知历史；省略 -Kind 清除全部。 #>
    [CmdletBinding()]
    param([string]$Kind = '', [string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'historyClear' -Body @{ kind = $Kind } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-OpenNotificationHistory {
    <# .SYNOPSIS 激活通知历史对应的来源应用。 #>
    [CmdletBinding()]
    param([string]$Id, [string]$SourceId, [string]$DataDir, [switch]$Portable)
    $body = [ordered]@{}
    if ($Id) { $body.id = $Id }
    if ($SourceId) { $body.sourceId = $SourceId }
    Invoke-DotIsleCommand -Name 'historyOpen' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-PlaySoundPreview {
    <# .SYNOPSIS 试听通知音效；-Todo 试听待办音效。 #>
    [CmdletBinding()]
    param([switch]$Todo, [string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'soundPreview' -Body @{ todo = [bool]$Todo } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-PlayDeviceSoundPreview {
    <# .SYNOPSIS 试听设备提示音效。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'deviceSoundPreview' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-ShowDevicePreview {
    <# .SYNOPSIS 显示设备连接提示预览；-Disconnected 显示断开样式。 #>
    [CmdletBinding()]
    param([string]$Kind = '', [switch]$Disconnected, [string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'devicePreview' -Body @{ kind = $Kind; connected = (-not $Disconnected) } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-ShowOsdPreview {
    <# .SYNOPSIS 显示系统提示预览（Caps / Num / Mic / Touchpad）；-Off 显示关闭状态。 #>
    [CmdletBinding()]
    param(
        [ValidateSet('Caps', 'Num', 'Mic', 'Touchpad')][string]$Kind = 'Caps',
        [switch]$Off,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'osdPreview' -Body @{ kind = $Kind.ToLowerInvariant(); on = (-not $Off) } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SelectSound {
    <# .SYNOPSIS 选择音效类别使用的音效；-Source 为 Builtin 或 Custom。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Category,
        [string]$Kind,
        [ValidateSet('Builtin', 'Custom')][string]$Source = 'Builtin',
        [string]$DataDir, [switch]$Portable
    )
    $normalizedSource = 'Builtin'
    if ($Source -eq 'Custom') { $normalizedSource = 'Custom' }
    $body = [ordered]@{ category = $Category; source = $normalizedSource }
    if ($PSBoundParameters.ContainsKey('Kind')) { $body.kind = $Kind }
    Invoke-DotIsleCommand -Name 'soundSelect' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-ResetBuiltinSounds {
    <# .SYNOPSIS 恢复内置音效。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'resetBuiltinSounds' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SaveAppRule {
    <# .SYNOPSIS 新增或更新应用提醒规则；-Trigger 为 enter 或 foregroundDaily。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$ExecutablePath,
        [string]$Id,
        [string]$Name = '',
        [string]$Message = '',
        [ValidateSet('enter', 'foregroundDaily')][string]$Trigger = 'enter',
        [switch]$Disabled,
        [ValidateRange(5, 60)][int]$CooldownMinutes = 30,
        [ValidateRange(10, 240)][int]$ThresholdMinutes = 60,
        [double]$Revision,
        [string]$DataDir, [switch]$Portable
    )
    $normalizedTrigger = 'enter'
    if ($Trigger -eq 'foregroundDaily') { $normalizedTrigger = 'foregroundDaily' }
    $body = [ordered]@{ name = $Name; message = $Message; executablePath = $ExecutablePath; trigger = $normalizedTrigger
        enabled = (-not $Disabled); cooldownMinutes = $CooldownMinutes; thresholdMinutes = $ThresholdMinutes }
    if ($PSBoundParameters.ContainsKey('Id')) { $body.id = $Id }
    if ($PSBoundParameters.ContainsKey('Revision')) { $body.revision = $Revision }
    Invoke-DotIsleCommand -Name 'appRuleSave' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-InvokeAppRuleAction {
    <# .SYNOPSIS 操作应用提醒规则：Delete / Enable / Disable / DisableToday / SnoozeForeground10。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [Parameter(Mandatory)][ValidateSet('delete', 'enable', 'disable', 'disableToday', 'snoozeForeground10')][string]$Action,
        [double]$Revision,
        [string]$DataDir, [switch]$Portable
    )
    $actionNames = @{ delete = 'delete'; enable = 'enable'; disable = 'disable'; disabletoday = 'disableToday'; snoozeforeground10 = 'snoozeForeground10' }
    $body = [ordered]@{ id = $Id; action = $actionNames[$Action.ToLowerInvariant()] }
    if ($PSBoundParameters.ContainsKey('Revision')) { $body.revision = $Revision }
    Invoke-DotIsleCommand -Name 'appRuleAction' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-ClearAppRuleUsage {
    <# .SYNOPSIS 清除应用规则使用计数。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'appRuleClearUsage' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-GetForegroundInfo {
    <# .SYNOPSIS 获取当前前台窗口信息。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'foregroundInfo' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SetImConfig {
    <# .SYNOPSIS 更新 IM 消息聚合与 Windows UIA 正文读取配置。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][hashtable]$Config,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'imConfigure' -Body $Config -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SyncImMessages {
    <# .SYNOPSIS 刷新 IM 聚合状态并按需触发未读会话的正文读取。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'imRefresh' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-FocusImConversation {
    <# .SYNOPSIS 跳回对应 IM 聊天窗口并标记该会话已读。 #>
    [CmdletBinding()]
    param([string]$Id, [string]$Platform, [string]$DataDir, [switch]$Portable)
    $body = [ordered]@{}
    if ($Id) { $body.id = $Id }
    if ($Platform) { $body.platform = $Platform }
    Invoke-DotIsleCommand -Name 'imFocus' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-DismissImConversation {
    <# .SYNOPSIS 忽略/已读指定 IM 会话，或清空全部未读会话。 #>
    [CmdletBinding()]
    param([string]$Id, [switch]$All, [string]$DataDir, [switch]$Portable)
    $body = [ordered]@{ all = [bool]$All }
    if ($Id) { $body.id = $Id }
    Invoke-DotIsleCommand -Name 'imDismiss' -Body $body -DataDir $DataDir -Portable:$Portable
}

# ---------------------------------------------------------------------------
# 系统
# ---------------------------------------------------------------------------

function DotIsle-SwitchMicMute {
    <# .SYNOPSIS 切换麦克风静音。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'toggleMicMute' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SetWidgetVolume {
    <# .SYNOPSIS 调节系统音量；-Step 为 0–10（5 表示不变），-Mute 切换静音。 #>
    [CmdletBinding()]
    param(
        [ValidateRange(0, 10)][int]$Step = 5,
        [switch]$Mute,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'widgetVolume' -Body @{ step = $Step; mute = [bool]$Mute } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SetWeatherCity {
    <# .SYNOPSIS 设置天气城市。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$City,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'weatherSetCity' -Body @{ city = $City } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-UpdateWeatherLocation {
    <# .SYNOPSIS 按当前位置更新天气；可同时保存 -City。 #>
    [CmdletBinding()]
    param([string]$City, [string]$DataDir, [switch]$Portable)
    $body = [ordered]@{}
    if ($City) { $body.city = $City }
    Invoke-DotIsleCommand -Name 'weatherLocate' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-UpdateWeather {
    <# .SYNOPSIS 刷新天气数据；可同时指定 -City。 #>
    [CmdletBinding()]
    param([string]$City, [string]$DataDir, [switch]$Portable)
    $body = [ordered]@{}
    if ($City) { $body.city = $City }
    Invoke-DotIsleCommand -Name 'weatherRefresh' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SaveDiagnostics {
    <# .SYNOPSIS 收集诊断信息（版本、进程、显示器、最近错误）并返回保存路径。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'collectLogs' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SyncSystemState {
    <# .SYNOPSIS 立即重新同步显示器与硬件遥测。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'synchronize' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-ClearLastError {
    <# .SYNOPSIS 清除原生层记录的最近错误。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'clearError' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-GetUsbDrives {
    <# .SYNOPSIS 列出可安全弹出的可移动 USB 卷。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'usbList' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-EjectUsbDrive {
    <# .SYNOPSIS 安全弹出指定可移动盘符（例如 E:）。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Drive,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'usbEject' -Body @{ drive = $Drive } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-OpenUsbDrive {
    <# .SYNOPSIS 在资源管理器中打开指定可移动盘符。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Drive,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'usbOpen' -Body @{ drive = $Drive } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-GetSystemToggleStatus {
    <# .SYNOPSIS 查询系统快捷开关状态（bluetooth / wifi / nightLight / micMute）。 #>
    [CmdletBinding()]
    param([string]$Target, [string]$DataDir, [switch]$Portable)
    $body = [ordered]@{}
    if ($Target) { $body.target = $Target }
    Invoke-DotIsleCommand -Name 'systemToggleStatus' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SetSystemToggle {
    <# .SYNOPSIS 切换系统快捷开关。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Target,
        [string]$Action,
        [bool]$Enabled,
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{ target = $Target }
    if ($PSBoundParameters.ContainsKey('Action')) { $body.action = $Action }
    if ($PSBoundParameters.ContainsKey('Enabled')) { $body.enabled = $Enabled }
    Invoke-DotIsleCommand -Name 'systemToggle' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-GetAudioOutputs {
    <# .SYNOPSIS 列出当前可用的系统音频输出设备。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'audioOutputList' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SetAudioOutput {
    <# .SYNOPSIS 切换默认音频输出设备。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [hashtable]$Options = @{},
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{ id = $Id }
    foreach ($key in $Options.Keys) { $body[$key] = $Options[$key] }
    Invoke-DotIsleCommand -Name 'audioOutputSwitch' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-GetBluetoothDevices {
    <# .SYNOPSIS 列出当前已配对或可见的蓝牙设备状态。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'bluetoothDeviceList' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-InvokeBluetoothDeviceControl {
    <# .SYNOPSIS 控制指定蓝牙设备（如连接或断开）。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [Parameter(Mandatory)][string]$Action,
        [hashtable]$Options = @{},
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{ id = $Id; action = $Action }
    foreach ($key in $Options.Keys) { $body[$key] = $Options[$key] }
    Invoke-DotIsleCommand -Name 'bluetoothDeviceControl' -Body $body -DataDir $DataDir -Portable:$Portable
}

# ---------------------------------------------------------------------------
# 设置
# ---------------------------------------------------------------------------

function DotIsle-OpenSettings {
    <# .SYNOPSIS 打开控制中心；-Page 指定页面，-Action 支持 widgetConfigure / todoEdit。 #>
    [CmdletBinding()]
    param([string]$Page, [string]$Action, [string]$TargetId, [string]$DataDir, [switch]$Portable)
    $body = [ordered]@{}
    if ($Page) { $body.page = $Page }
    if ($Action) { $body.action = $Action }
    if ($TargetId) { $body.id = $TargetId }
    Invoke-DotIsleCommand -Name 'settings' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-OpenFocusSettings {
    <# .SYNOPSIS 打开控制中心的专注/计时页面。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'settingsFocus' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-UpdateSetting {
    <# .SYNOPSIS 修改一项设置；键名与类型见 state.settings 或原生默认设置。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Key,
        [Parameter(Mandatory)][AllowNull()][object]$Value,
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{ key = $Key; value = $Value }
    Invoke-DotIsleCommand -Name 'update' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-ResetMotion {
    <# .SYNOPSIS 重置动效设置。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'resetMotion' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-ResetAppearance {
    <# .SYNOPSIS 重置外观设置（浮动、字号、紧凑宽度）。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'resetAppearance' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-ResetSettingsColors {
    <# .SYNOPSIS 重置控制中心强调色。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'resetSettingsColors' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SwitchAutoStart {
    <# .SYNOPSIS 切换开机自启。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'toggleAutoStart' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-ReloadSettings {
    <# .SYNOPSIS 重新从磁盘加载设置文件。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'reloadSettings' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-GetHotkeyStatus {
    <# .SYNOPSIS 读取灵动岛全局热键绑定与最近一次注册报告。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'hotkeyStatus' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SetHotkey {
    <# .SYNOPSIS 更新全局热键（可传单个 Action/Hotkey 或完整 Bindings 映射）。 #>
    [CmdletBinding()]
    param(
        [string]$Action,
        [string]$Hotkey,
        [hashtable]$Bindings,
        [string]$DataDir, [switch]$Portable
    )
    if ($PSBoundParameters.ContainsKey('Bindings')) {
        Invoke-DotIsleCommand -Name 'hotkeyUpdate' -Body @{ bindings = $Bindings } -DataDir $DataDir -Portable:$Portable
        return
    }
    $body = [ordered]@{}
    if ($PSBoundParameters.ContainsKey('Action')) { $body.action = $Action }
    if ($PSBoundParameters.ContainsKey('Hotkey')) { $body.hotkey = $Hotkey }
    Invoke-DotIsleCommand -Name 'hotkeyUpdate' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-ResetHotkeys {
    <# .SYNOPSIS 将全局热键恢复为默认绑定。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'hotkeyReset' -DataDir $DataDir -Portable:$Portable
}

# ---------------------------------------------------------------------------
# 扩展与插件
# ---------------------------------------------------------------------------

function DotIsle-EnableExtension {
    <# .SYNOPSIS 开关内置扩展：mail / widgets / quota / hydration / sedentary / calendar。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][ValidateSet('mail', 'widgets', 'quota', 'hydration', 'sedentary', 'calendar')][string]$Id,
        [switch]$Disabled,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'extensionSetEnabled' -Body @{ id = $Id.ToLowerInvariant(); enabled = (-not $Disabled) } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SetReminderPlugin {
    <# .SYNOPSIS 配置提醒扩展（hydration / sedentary）的间隔、目标与份量。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][ValidateSet('hydration', 'sedentary')][string]$Id,
        [switch]$Disabled,
        [int]$Minutes,
        [double]$GoalMl,
        [double]$DailyGoalMl,
        [double]$ServingMl,
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{ id = $Id.ToLowerInvariant() }
    if ($PSBoundParameters.ContainsKey('Disabled')) { $body.enabled = (-not $Disabled) }
    if ($PSBoundParameters.ContainsKey('Minutes')) { $body.minutes = $Minutes }
    if ($PSBoundParameters.ContainsKey('GoalMl')) { $body.goalMl = $GoalMl }
    if ($PSBoundParameters.ContainsKey('DailyGoalMl')) { $body.dailyGoalMl = $DailyGoalMl }
    if ($PSBoundParameters.ContainsKey('ServingMl')) { $body.servingMl = $ServingMl }
    Invoke-DotIsleCommand -Name 'reminderPluginConfigure' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-AddHydration {
    <# .SYNOPSIS 记录一次饮水（按配置的份量累加今日饮水量）。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'hydrationRecord' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SetAiQuotaConfig {
    <# .SYNOPSIS 按字段合并写入 AiQuotaMonitor 配置。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][hashtable]$Config,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'aiQuotaConfigure' -Body $Config -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SyncAiQuota {
    <# .SYNOPSIS 立即刷新 AI 额度。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'aiQuotaRefresh' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-AddAiQuotaSource {
    <# .SYNOPSIS 新增或替换 AI 额度来源（需含 id、provider、site、name，可选 agent）。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][hashtable]$Source,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'aiQuotaSourceAdd' -Body $Source -DataDir $DataDir -Portable:$Portable
}

function DotIsle-RemoveAiQuotaSource {
    <# .SYNOPSIS 移除 AI 额度来源。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'aiQuotaSourceRemove' -Body @{ id = $Id } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SetAiQuotaSourceAgent {
    <# .SYNOPSIS 设置额度来源的余额检测方式（agent）；省略 -Agent 清除。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$Agent,
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{ id = $Id }
    if ($PSBoundParameters.ContainsKey('Agent')) { $body.agent = $Agent }
    Invoke-DotIsleCommand -Name 'aiQuotaSourceTrigger' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-InstallPlugin {
    <# .SYNOPSIS 导入本地插件目录。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Path,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'pluginInstall' -Body @{ path = $Path } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-EnablePlugin {
    <# .SYNOPSIS 启用或（-Disabled）停用插件。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [switch]$Disabled,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'pluginEnable' -Body @{ id = $Id; enabled = (-not $Disabled) } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-RemovePlugin {
    <# .SYNOPSIS 移除插件。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'pluginRemove' -Body @{ id = $Id } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-InvokePluginAction {
    <# .SYNOPSIS 调用插件按钮声明的动作；-Surface 为 island / overview / desktop。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$PluginId,
        [Parameter(Mandatory)][string]$ActionId,
        [ValidateSet('island', 'overview', 'desktop')][string]$Surface = 'island',
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'pluginActionInvoke' -Body @{ pluginId = $PluginId; surface = $Surface.ToLowerInvariant(); actionId = $ActionId } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SetAiSessionConfig {
    <# .SYNOPSIS 更新 AI 会话监测配置。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][hashtable]$Config,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'aiSessionConfigure' -Body $Config -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SyncAiSessions {
    <# .SYNOPSIS 立即刷新 AI 会话状态。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'aiSessionRefresh' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SendAiSessionResponse {
    <# .SYNOPSIS 响应 AI 会话等待中的权限或输入请求。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [Parameter(Mandatory)][string]$Action,
        [hashtable]$Options = @{},
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{ id = $Id; action = $Action }
    foreach ($key in $Options.Keys) { $body[$key] = $Options[$key] }
    Invoke-DotIsleCommand -Name 'aiSessionRespond' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-FocusAiSession {
    <# .SYNOPSIS 聚焦指定 AI 会话对应的终端或编辑器窗口。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [hashtable]$Options = @{},
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{ id = $Id }
    foreach ($key in $Options.Keys) { $body[$key] = $Options[$key] }
    Invoke-DotIsleCommand -Name 'aiSessionFocus' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-InstallAiSessionHook {
    <# .SYNOPSIS 为指定 AI 代理安装或更新会话钩子。 #>
    [CmdletBinding()]
    param(
        [string]$Agent,
        [hashtable]$Options = @{},
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{}
    if ($Agent) { $body.agent = $Agent }
    foreach ($key in $Options.Keys) { $body[$key] = $Options[$key] }
    Invoke-DotIsleCommand -Name 'aiSessionInstallHook' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SetCalendarConfig {
    <# .SYNOPSIS 更新日历同步配置。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][hashtable]$Config,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'calendarConfigure' -Body $Config -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SyncCalendar {
    <# .SYNOPSIS 立即刷新日历日程。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'calendarRefresh' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-AddCalendarSource {
    <# .SYNOPSIS 添加或更新日历订阅源。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][hashtable]$Source,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'calendarSourceAdd' -Body $Source -DataDir $DataDir -Portable:$Portable
}

function DotIsle-RemoveCalendarSource {
    <# .SYNOPSIS 移除日历订阅源。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'calendarSourceRemove' -Body @{ id = $Id } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-TestCalendarSource {
    <# .SYNOPSIS 测试日历订阅源连通性与解析结果。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][hashtable]$Source,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'calendarTestSource' -Body $Source -DataDir $DataDir -Portable:$Portable
}

function DotIsle-OpenCalendarMeeting {
    <# .SYNOPSIS 打开日历会议链接或详情。 #>
    [CmdletBinding()]
    param(
        [string]$Id,
        [string]$Url,
        [hashtable]$Options = @{},
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{}
    if ($Id) { $body.id = $Id }
    if ($Url) { $body.url = $Url }
    foreach ($key in $Options.Keys) { $body[$key] = $Options[$key] }
    Invoke-DotIsleCommand -Name 'calendarOpenMeeting' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SendMailNotification {
    <# .SYNOPSIS 触发智能邮箱提醒通知。 #>
    [CmdletBinding()]
    param(
        [hashtable]$Payload = @{},
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'mailNotify' -Body $Payload -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SyncPluginCards {
    <# .SYNOPSIS 刷新插件卡片状态。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'pluginCardsRefresh' -DataDir $DataDir -Portable:$Portable
}

# ---------------------------------------------------------------------------
# 桌面组件与概览组件
# ---------------------------------------------------------------------------

function DotIsle-AddWidget {
    <# .SYNOPSIS 添加桌面组件；-Options 可传额外字段（如 pluginId、city）。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Kind,
        [string]$Size,
        [hashtable]$Config,
        [string]$Id,
        [hashtable]$Options = @{},
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{ kind = $Kind }
    if ($PSBoundParameters.ContainsKey('Size')) { $body.size = $Size }
    if ($PSBoundParameters.ContainsKey('Config')) { $body.config = $Config }
    if ($PSBoundParameters.ContainsKey('Id')) { $body.id = $Id }
    foreach ($key in $Options.Keys) { $body[$key] = $Options[$key] }
    Invoke-DotIsleCommand -Name 'widgetAdd' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-UpdateWidget {
    <# .SYNOPSIS 更新桌面组件；-ConfigPatch 合并进现有 config。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [hashtable]$Patch,
        [hashtable]$ConfigPatch,
        [hashtable]$Options = @{},
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{ id = $Id }
    if ($PSBoundParameters.ContainsKey('Patch')) { foreach ($key in $Patch.Keys) { $body[$key] = $Patch[$key] } }
    foreach ($key in $Options.Keys) { $body[$key] = $Options[$key] }
    if ($PSBoundParameters.ContainsKey('ConfigPatch')) { $body.configPatch = $ConfigPatch }
    Invoke-DotIsleCommand -Name 'widgetUpdate' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-RemoveWidget {
    <# .SYNOPSIS 移除桌面组件。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'widgetRemove' -Body @{ id = $Id } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-OpenWidgetLauncher {
    <# .SYNOPSIS 启动 launcher 类型桌面组件的快捷入口。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'widgetLaunch' -Body @{ id = $Id } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SwitchWidgetPeek {
    <# .SYNOPSIS 切换桌面小组件顶层速览状态。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'widgetPeekToggle' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SetOverviewWidget {
    <# .SYNOPSIS 添加或更新概览组件。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Kind,
        [hashtable]$Config = @{},
        [string]$Id,
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{ kind = $Kind; config = $Config }
    if ($PSBoundParameters.ContainsKey('Id')) { $body.id = $Id }
    Invoke-DotIsleCommand -Name 'overviewWidgetSet' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-RemoveOverviewWidget {
    <# .SYNOPSIS 移除概览组件（按 -Id 或 -Kind）。 #>
    [CmdletBinding()]
    param([string]$Id, [string]$Kind, [string]$DataDir, [switch]$Portable)
    $body = [ordered]@{}
    if ($Id) { $body.id = $Id }
    if ($Kind) { $body.kind = $Kind }
    Invoke-DotIsleCommand -Name 'overviewWidgetRemove' -Body $body -DataDir $DataDir -Portable:$Portable
}

# ---------------------------------------------------------------------------
# 更新
# ---------------------------------------------------------------------------

function DotIsle-SetUpdateChannel {
    <# .SYNOPSIS 切换更新渠道：stable 或 beta。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][ValidateSet('stable', 'beta')][string]$Channel,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'updateChannel' -Body $Channel.ToLowerInvariant() -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SetUpdateSource {
    <# .SYNOPSIS 切换更新源：gitcode、gitee 或 github。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][ValidateSet('gitcode', 'gitee', 'github')][string]$Source,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'updateSource' -Body $Source.ToLowerInvariant() -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SearchSoftwareUpdate {
    <# .SYNOPSIS 检查点屿更新。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'updateCheck' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-StartUpdateDownload {
    <# .SYNOPSIS 开始下载更新。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'updateDownload' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-StopUpdate {
    <# .SYNOPSIS 取消更新下载。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'updateCancel' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-GetUpdateReleaseNotes {
    <# .SYNOPSIS 获取当前版本的发行说明。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'updateReview' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-InstallUpdate {
    <# .SYNOPSIS 安装已下载的更新并退出当前进程。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'updateInstall' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SkipSoftwareUpdate {
    <# .SYNOPSIS 跳过指定版本的更新提醒。 #>
    [CmdletBinding()]
    param(
        [string]$Version,
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{}
    if ($Version) { $body.version = $Version }
    Invoke-DotIsleCommand -Name 'updateSkip' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-UnskipSoftwareUpdate {
    <# .SYNOPSIS 取消已跳过版本的忽略状态。 #>
    [CmdletBinding()]
    param(
        [string]$Version,
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{}
    if ($Version) { $body.version = $Version }
    Invoke-DotIsleCommand -Name 'updateUnskip' -Body $body -DataDir $DataDir -Portable:$Portable
}

# ---------------------------------------------------------------------------
# 效率工具（文件暂存架、剪贴板历史、消息收件箱）
# ---------------------------------------------------------------------------

function DotIsle-AddShelfItem {
    <# .SYNOPSIS 向灵动岛文件暂存架添加本地文件或目录。 #>
    [CmdletBinding()]
    param(
        [string[]]$Paths,
        [hashtable]$Payload = @{},
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{}
    foreach ($key in $Payload.Keys) { $body[$key] = $Payload[$key] }
    if ($PSBoundParameters.ContainsKey('Paths')) { $body.paths = @($Paths) }
    Invoke-DotIsleCommand -Name 'shelfAdd' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-RemoveShelfItem {
    <# .SYNOPSIS 从文件暂存架移除指定条目。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'shelfRemove' -Body @{ id = $Id } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-ClearShelf {
    <# .SYNOPSIS 清空文件暂存架。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'shelfClear' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-OpenShelfItem {
    <# .SYNOPSIS 打开暂存架中的指定文件。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'shelfOpen' -Body @{ id = $Id } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-RevealShelfItem {
    <# .SYNOPSIS 在资源管理器中定位暂存架条目。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'shelfReveal' -Body @{ id = $Id } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-StartShelfDragOut {
    <# .SYNOPSIS 触发暂存架条目的原生拖出操作。 #>
    [CmdletBinding()]
    param(
        [string]$Id,
        [string[]]$Ids,
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{}
    if ($Id) { $body.id = $Id }
    if ($PSBoundParameters.ContainsKey('Ids')) { $body.ids = @($Ids) }
    Invoke-DotIsleCommand -Name 'shelfDragOut' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-CopyShelfItem {
    <# .SYNOPSIS 将暂存架条目复制到系统剪贴板。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'shelfCopyToClipboard' -Body @{ id = $Id } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-PruneMissingShelfItems {
    <# .SYNOPSIS 清理暂存架中已失效或不存在的文件条目。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'shelfPruneMissing' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-PruneExpiredShelfItems {
    <# .SYNOPSIS 清理暂存架中已过期的文件条目。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'shelfPruneExpired' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SetShelfItemPin {
    <# .SYNOPSIS 置顶或（-Unpin）取消置顶暂存架条目。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [switch]$Unpin,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'shelfPin' -Body @{ id = $Id; pinned = (-not $Unpin) } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-CaptureClipboard {
    <# .SYNOPSIS 立即抓取当前系统剪贴板内容并写入历史。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'clipboardCapture' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SearchClipboard {
    <# .SYNOPSIS 按关键字搜索剪贴板历史。 #>
    [CmdletBinding()]
    param(
        [string]$Query = '',
        [hashtable]$Options = @{},
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{ query = $Query }
    foreach ($key in $Options.Keys) { $body[$key] = $Options[$key] }
    Invoke-DotIsleCommand -Name 'clipboardSearch' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-CopyClipboardItem {
    <# .SYNOPSIS 将指定剪贴板历史条目写回系统剪贴板。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'clipboardCopy' -Body @{ id = $Id } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-PasteClipboardItem {
    <# .SYNOPSIS 将指定剪贴板历史条目粘贴到当前活动窗口。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'clipboardPaste' -Body @{ id = $Id } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-StartClipboardDragOut {
    <# .SYNOPSIS 触发剪贴板历史条目的拖出操作。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'clipboardDragOut' -Body @{ id = $Id } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SetClipboardItemPin {
    <# .SYNOPSIS 置顶或（-Unpin）取消置顶剪贴板历史条目。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [switch]$Unpin,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'clipboardPin' -Body @{ id = $Id; pinned = (-not $Unpin) } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-RemoveClipboardItem {
    <# .SYNOPSIS 移除指定剪贴板历史条目。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'clipboardRemove' -Body @{ id = $Id } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-ClearClipboard {
    <# .SYNOPSIS 清空剪贴板历史。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'clipboardClear' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-MarkInboxRead {
    <# .SYNOPSIS 将收件箱中的指定消息标记为已读。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'inboxMarkRead' -Body @{ id = $Id } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-MarkAllInboxRead {
    <# .SYNOPSIS 将收件箱中全部消息标记为已读。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'inboxMarkAllRead' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-RemoveInboxItem {
    <# .SYNOPSIS 从收件箱移除指定消息。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$DataDir, [switch]$Portable
    )
    Invoke-DotIsleCommand -Name 'inboxRemove' -Body @{ id = $Id } -DataDir $DataDir -Portable:$Portable
}

function DotIsle-ClearInbox {
    <# .SYNOPSIS 清空收件箱消息。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'inboxClear' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-InvokeInboxAction {
    <# .SYNOPSIS 执行收件箱消息的交互动作。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [Parameter(Mandatory)][string]$Action,
        [hashtable]$Options = @{},
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{ id = $Id; action = $Action }
    foreach ($key in $Options.Keys) { $body[$key] = $Options[$key] }
    Invoke-DotIsleCommand -Name 'inboxAction' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-SyncInbox {
    <# .SYNOPSIS 刷新收件箱状态。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'inboxRefresh' -DataDir $DataDir -Portable:$Portable
}

# ---------------------------------------------------------------------------
# 扩展模块热更新与回滚
# ---------------------------------------------------------------------------

function DotIsle-SyncModules {
    <# .SYNOPSIS 刷新扩展模块清单与状态。 #>
    [CmdletBinding()]
    param([string]$DataDir, [switch]$Portable)
    Invoke-DotIsleCommand -Name 'moduleRefresh' -DataDir $DataDir -Portable:$Portable
}

function DotIsle-StageModule {
    <# .SYNOPSIS 下载并暂存指定扩展模块版本（需提供 -Id 与 -Path）。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [Parameter(Mandatory)][string]$Path,
        [hashtable]$Options = @{},
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{ id = $Id; path = $Path }
    foreach ($key in $Options.Keys) { $body[$key] = $Options[$key] }
    Invoke-DotIsleCommand -Name 'moduleStage' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-ApplyModule {
    <# .SYNOPSIS 应用已暂存的扩展模块更新。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [hashtable]$Options = @{},
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{ id = $Id }
    foreach ($key in $Options.Keys) { $body[$key] = $Options[$key] }
    Invoke-DotIsleCommand -Name 'moduleApply' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-CancelModule {
    <# .SYNOPSIS 取消正在进行的扩展模块任务。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [hashtable]$Options = @{},
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{ id = $Id }
    foreach ($key in $Options.Keys) { $body[$key] = $Options[$key] }
    Invoke-DotIsleCommand -Name 'moduleCancel' -Body $body -DataDir $DataDir -Portable:$Portable
}

function DotIsle-RollbackModule {
    <# .SYNOPSIS 将扩展模块回滚到上一个稳定版本。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [hashtable]$Options = @{},
        [string]$DataDir, [switch]$Portable
    )
    $body = [ordered]@{ id = $Id }
    foreach ($key in $Options.Keys) { $body[$key] = $Options[$key] }
    Invoke-DotIsleCommand -Name 'moduleRollback' -Body $body -DataDir $DataDir -Portable:$Portable
}

Export-ModuleMember -Function @(
    'DotIsle-PushMsg', 'DotIsle-RemoveMsg', 'DotIsle-GetStatus', 'DotIsle-GetState',
    'DotIsle-GetCapabilities', 'DotIsle-GetCommands', 'DotIsle-InvokeCommand', 'DotIsle-WaitAction',
    'DotIsle-WaitState', 'DotIsle-SetIslandState', 'DotIsle-ExpandIsland', 'DotIsle-SelectIslandComponent',
    'DotIsle-SwitchIslandComponent', 'DotIsle-ClearIslandNotice', 'DotIsle-ShowIslandPreview',
    'DotIsle-SetPersistentConfig', 'DotIsle-InvokeGesturePractice', 'DotIsle-ShowMonitorIdentify', 'DotIsle-InvokeMediaAction',
    'DotIsle-AddFavoriteTrack', 'DotIsle-EnableNeteaseSilent', 'DotIsle-ShowPlaybackPreview',
    'DotIsle-NewTimer', 'DotIsle-InvokeTimerAction',
    'DotIsle-EditTimerWorkflow', 'DotIsle-SaveWorkflowTemplate', 'DotIsle-RemoveWorkflowTemplate',
    'DotIsle-ResumeFocus', 'DotIsle-DismissFocusResume', 'DotIsle-GetTodos', 'DotIsle-SaveTodo',
    'DotIsle-RestoreTodo', 'DotIsle-CompleteTodo', 'DotIsle-RemoveTodo', 'DotIsle-InvokeTodoSnooze',
    'DotIsle-TestQuickReminder', 'DotIsle-SaveQuickReminder', 'DotIsle-SwitchNotificationPause',
    'DotIsle-ShowNotificationPreview', 'DotIsle-GetNotificationSourceIcon', 'DotIsle-ClearNotificationHistory',
    'DotIsle-OpenNotificationHistory', 'DotIsle-PlaySoundPreview', 'DotIsle-PlayDeviceSoundPreview',
    'DotIsle-ShowDevicePreview', 'DotIsle-ShowOsdPreview', 'DotIsle-SelectSound',
    'DotIsle-ResetBuiltinSounds', 'DotIsle-SaveAppRule', 'DotIsle-InvokeAppRuleAction',
    'DotIsle-ClearAppRuleUsage', 'DotIsle-GetForegroundInfo', 'DotIsle-SetImConfig',
    'DotIsle-SyncImMessages', 'DotIsle-FocusImConversation', 'DotIsle-DismissImConversation',
    'DotIsle-SwitchMicMute', 'DotIsle-SetWidgetVolume', 'DotIsle-SetWeatherCity',
    'DotIsle-UpdateWeatherLocation', 'DotIsle-UpdateWeather', 'DotIsle-SaveDiagnostics',
    'DotIsle-SyncSystemState', 'DotIsle-ClearLastError', 'DotIsle-GetUsbDrives',
    'DotIsle-EjectUsbDrive', 'DotIsle-OpenUsbDrive', 'DotIsle-GetSystemToggleStatus',
    'DotIsle-SetSystemToggle', 'DotIsle-GetAudioOutputs', 'DotIsle-SetAudioOutput',
    'DotIsle-GetBluetoothDevices', 'DotIsle-InvokeBluetoothDeviceControl',
    'DotIsle-OpenSettings', 'DotIsle-OpenFocusSettings', 'DotIsle-UpdateSetting',
    'DotIsle-ReloadSettings', 'DotIsle-ResetMotion', 'DotIsle-ResetAppearance',
    'DotIsle-ResetSettingsColors', 'DotIsle-SwitchAutoStart', 'DotIsle-GetHotkeyStatus',
    'DotIsle-SetHotkey', 'DotIsle-ResetHotkeys',
    'DotIsle-EnableExtension', 'DotIsle-SetReminderPlugin', 'DotIsle-AddHydration',
    'DotIsle-SetAiQuotaConfig', 'DotIsle-SyncAiQuota', 'DotIsle-AddAiQuotaSource',
    'DotIsle-RemoveAiQuotaSource', 'DotIsle-SetAiQuotaSourceAgent',
    'DotIsle-SetAiSessionConfig', 'DotIsle-SyncAiSessions', 'DotIsle-SendAiSessionResponse',
    'DotIsle-FocusAiSession', 'DotIsle-InstallAiSessionHook',
    'DotIsle-SetCalendarConfig', 'DotIsle-SyncCalendar', 'DotIsle-AddCalendarSource',
    'DotIsle-RemoveCalendarSource', 'DotIsle-TestCalendarSource', 'DotIsle-OpenCalendarMeeting',
    'DotIsle-SendMailNotification', 'DotIsle-SyncPluginCards',
    'DotIsle-InstallPlugin', 'DotIsle-EnablePlugin', 'DotIsle-RemovePlugin', 'DotIsle-InvokePluginAction',
    'DotIsle-AddWidget', 'DotIsle-UpdateWidget', 'DotIsle-RemoveWidget', 'DotIsle-OpenWidgetLauncher', 'DotIsle-SwitchWidgetPeek',
    'DotIsle-SetOverviewWidget', 'DotIsle-RemoveOverviewWidget',
    'DotIsle-AddShelfItem', 'DotIsle-RemoveShelfItem', 'DotIsle-ClearShelf', 'DotIsle-OpenShelfItem',
    'DotIsle-RevealShelfItem', 'DotIsle-StartShelfDragOut', 'DotIsle-CopyShelfItem',
    'DotIsle-PruneMissingShelfItems', 'DotIsle-PruneExpiredShelfItems', 'DotIsle-SetShelfItemPin',
    'DotIsle-CaptureClipboard', 'DotIsle-SearchClipboard', 'DotIsle-CopyClipboardItem',
    'DotIsle-PasteClipboardItem', 'DotIsle-StartClipboardDragOut', 'DotIsle-SetClipboardItemPin',
    'DotIsle-RemoveClipboardItem', 'DotIsle-ClearClipboard',
    'DotIsle-MarkInboxRead', 'DotIsle-MarkAllInboxRead', 'DotIsle-RemoveInboxItem',
    'DotIsle-ClearInbox', 'DotIsle-InvokeInboxAction', 'DotIsle-SyncInbox',
    'DotIsle-SetUpdateChannel', 'DotIsle-SetUpdateSource', 'DotIsle-SearchSoftwareUpdate',
    'DotIsle-StartUpdateDownload', 'DotIsle-StopUpdate', 'DotIsle-GetUpdateReleaseNotes',
    'DotIsle-InstallUpdate', 'DotIsle-SkipSoftwareUpdate', 'DotIsle-UnskipSoftwareUpdate',
    'DotIsle-SyncModules', 'DotIsle-StageModule', 'DotIsle-ApplyModule',
    'DotIsle-CancelModule', 'DotIsle-RollbackModule'
)
