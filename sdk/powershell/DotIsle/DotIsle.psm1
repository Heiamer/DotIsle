#requires -Version 5.1
Set-StrictMode -Version Latest

$script:DotIsleVersion = '6.0.2'
$script:DotIsleCommandGroups = [ordered]@{
    island        = @('toggleVisibility', 'expand', 'collapse', 'islandSelect', 'islandCycle', 'dismissNotice', 'islandPreview', 'updatePersistent', 'gesturePractice')
    media         = @('media', 'favorite', 'neteaseEnableSilent', 'playbackProgressPreview', 'musicLayoutPreview')
    timers        = @('timerCreate', 'timerAction', 'timerWorkflowEdit', 'workflowTemplateSave', 'workflowTemplateDelete', 'focusResume', 'focusResumeDismiss')
    todos         = @('todos', 'todoSave', 'todoRestore', 'todoComplete', 'todoDelete', 'todoSnooze', 'quickReminderPreview', 'quickReminderCommit')
    notifications = @('toggleNotifications', 'notificationPreview', 'notificationSourceIcon', 'historyClear', 'historyOpen', 'soundPreview', 'deviceSoundPreview', 'devicePreview', 'osdPreview', 'soundSelect', 'resetBuiltinSounds', 'appRuleSave', 'appRuleAction', 'appRuleClearUsage', 'foregroundInfo')
    system        = @('toggleMicMute', 'widgetVolume', 'weatherSetCity', 'weatherLocate', 'weatherRefresh', 'collectLogs', 'synchronize', 'clearError')
    settings      = @('settings', 'settingsFocus', 'update', 'resetMotion', 'resetAppearance', 'resetSettingsColors', 'toggleAutoStart')
    extensions    = @('extensionSetEnabled', 'reminderPluginConfigure', 'hydrationRecord', 'aiQuotaConfigure', 'aiQuotaRefresh', 'aiQuotaSourceAdd', 'aiQuotaSourceRemove', 'aiQuotaSourceTrigger', 'pluginInstall', 'pluginEnable', 'pluginRemove', 'pluginActionInvoke')
    widgets       = @('widgetAdd', 'widgetUpdate', 'widgetRemove', 'widgetLaunch', 'widgetPeekToggle', 'overviewWidgetSet', 'overviewWidgetRemove')
    updates       = @('updateChannel', 'updateSource', 'updateCheck', 'updateDownload', 'updateCancel', 'updateReview', 'updateInstall')
}

# ---------------------------------------------------------------------------
# 私有辅助函数
# ---------------------------------------------------------------------------

function Get-DotIsleEndpoint {
    param([string]$DataDir)
    $candidates = New-Object System.Collections.Generic.List[string]
    if ($DataDir) { $candidates.Add((Join-Path $DataDir 'api-endpoint.json')) }
    if ($env:DOTISLE_DATA) { $candidates.Add((Join-Path $env:DOTISLE_DATA 'api-endpoint.json')) }
    $candidates.Add((Join-Path (Get-Location).Path 'Data\api-endpoint.json'))
    if ($env:APPDATA) { $candidates.Add((Join-Path $env:APPDATA 'DotIsle\V3\api-endpoint.json')) }
    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath $candidate -PathType Leaf) {
            $endpoint = Get-Content -LiteralPath $candidate -Raw -Encoding UTF8 | ConvertFrom-Json
            if ([int]$endpoint.apiVersion -ne 1) { throw "不支持的 API 版本: $($endpoint.apiVersion)" }
            return $endpoint
        }
    }
    throw '未找到 api-endpoint.json；请确认点屿已启动，或用 -DataDir 指定数据目录。'
}

function Invoke-DotIsleRequest {
    param(
        [Parameter(Mandatory)][string]$Method,
        [Parameter(Mandatory)][string]$Path,
        [object]$Body,
        [bool]$HasBody = $false,
        [string]$DataDir
    )
    for ($attempt = 0; $attempt -lt 2; $attempt++) {
        $endpoint = Get-DotIsleEndpoint -DataDir $DataDir
        $headers = @{ Authorization = "Bearer $($endpoint.token)" }
        $uri = "$($endpoint.baseUrl)$Path"
        try {
            if ($HasBody) {
                if ($null -eq $Body) { $json = 'null' } else { $json = ConvertTo-Json -InputObject $Body -Depth 8 -Compress }
                $bytes = [System.Text.Encoding]::UTF8.GetBytes($json)
                return Invoke-RestMethod -Uri $uri -Method $Method -Headers $headers -ContentType 'application/json; charset=utf-8' -Body $bytes -ErrorAction Stop
            }
            return Invoke-RestMethod -Uri $uri -Method $Method -Headers $headers -ErrorAction Stop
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
        [string]$DataDir
    )
    Invoke-DotIsleRequest -Method Post -Path "/api/v1/commands/$([uri]::EscapeDataString($Name))" -Body $Body -HasBody $true -DataDir $DataDir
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
    param([string]$DataDir)
    Invoke-DotIsleRequest -Method Get -Path '/api/v1/capabilities' -DataDir $DataDir
}

function DotIsle-GetCommands {
    <# .SYNOPSIS 返回按分组排列的全部公开功能命令。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    $capabilities = Invoke-DotIsleRequest -Method Get -Path '/api/v1/capabilities' -DataDir $DataDir
    if ($capabilities.PSObject.Properties['commands'] -and $capabilities.commands) { return $capabilities.commands }
    return $script:DotIsleCommandGroups
}

function DotIsle-GetStatus {
    <# .SYNOPSIS 获取当前展示条目、选中组件与灵动岛可见性。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleRequest -Method Get -Path '/api/v1/status' -DataDir $DataDir
}

function DotIsle-GetState {
    <# .SYNOPSIS 获取原生状态快照（设置、活动、媒体、计时器、待办、扩展、apiDisplayActions 等）。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleRequest -Method Get -Path '/api/v1/state' -DataDir $DataDir
}

function DotIsle-InvokeCommand {
    <# .SYNOPSIS 调用任意公开功能命令；完整列表见 DotIsle-GetCommands。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory, Position = 0)][string]$Name,
        [Parameter(Position = 1)][object]$Value,
        [string]$DataDir
    )
    $body = $null
    if ($PSBoundParameters.ContainsKey('Value')) { $body = $Value }
    Invoke-DotIsleCommand -Name $Name -Body $body -DataDir $DataDir
}

function DotIsle-WaitState {
    <# .SYNOPSIS 轮询状态快照直到脚本块返回真，超时返回 $null。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][scriptblock]$Predicate,
        [double]$TimeoutSeconds = 20,
        [ValidateRange(50, 10000)][int]$IntervalMilliseconds = 250,
        [string]$DataDir
    )
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    while ($true) {
        $state = Invoke-DotIsleRequest -Method Get -Path '/api/v1/state' -DataDir $DataDir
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
        [string]$DataDir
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
    Invoke-DotIsleRequest -Method Post -Path '/api/v1/display' -Body $body -HasBody $true -DataDir $DataDir
}

function DotIsle-RemoveMsg {
    <# .SYNOPSIS 移除一条展示信息。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory, Position = 0)][string]$Id,
        [string]$DataDir
    )
    Assert-DotIsleId $Id
    Invoke-DotIsleRequest -Method Delete -Path "/api/v1/display/$([uri]::EscapeDataString($Id))" -DataDir $DataDir
}

function DotIsle-WaitAction {
    <# .SYNOPSIS 等待用户点击展示条目的选项按钮，返回 { sequence, id, index, option }，超时返回 $null。 #>
    [CmdletBinding()]
    param(
        [string]$Id,
        [long]$AfterSequence = 0,
        [double]$TimeoutSeconds = 20,
        [ValidateRange(50, 10000)][int]$IntervalMilliseconds = 250,
        [string]$DataDir
    )
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    while ($true) {
        $state = Invoke-DotIsleRequest -Method Get -Path '/api/v1/state' -DataDir $DataDir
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
        [string]$DataDir
    )
    $name = switch ($State) {
        'Expanded' { 'expand' }
        'Collapsed' { 'collapse' }
        default { 'toggleVisibility' }
    }
    Invoke-DotIsleCommand -Name $name -DataDir $DataDir
}

function DotIsle-ExpandIsland {
    <# .SYNOPSIS 展开灵动岛。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'expand' -DataDir $DataDir
}

function DotIsle-SelectIslandComponent {
    <# .SYNOPSIS 选中活动组件，例如 music、todos、api:example.build。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory, Position = 0)][string]$Id,
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'islandSelect' -Body $Id -DataDir $DataDir
}

function DotIsle-SwitchIslandComponent {
    <# .SYNOPSIS 向前或向后（-Backward）切换活动组件。 #>
    [CmdletBinding()]
    param([switch]$Backward, [string]$DataDir)
    $step = 1
    if ($Backward) { $step = -1 }
    Invoke-DotIsleCommand -Name 'islandCycle' -Body $step -DataDir $DataDir
}

function DotIsle-ClearIslandNotice {
    <# .SYNOPSIS 关闭当前通知/提示。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'dismissNotice' -DataDir $DataDir
}

function DotIsle-ShowIslandPreview {
    <# .SYNOPSIS 生成灵动岛预览图（返回 png 等字段）。-Options 可传 mini、gap、mode、radius、dual。 #>
    [CmdletBinding()]
    param([hashtable]$Options = @{}, [string]$DataDir)
    Invoke-DotIsleCommand -Name 'islandPreview' -Body $Options -DataDir $DataDir
}

function DotIsle-SetPersistentConfig {
    <# .SYNOPSIS 保存常驻模式配置；-Config 为 persistent 对象或已包含 persistent 键的完整请求。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][hashtable]$Config,
        [string]$DataDir
    )
    if ($Config.ContainsKey('persistent')) { $body = $Config } else { $body = @{ persistent = $Config } }
    Invoke-DotIsleCommand -Name 'updatePersistent' -Body $body -DataDir $DataDir
}

function DotIsle-InvokeGesturePractice {
    <# .SYNOPSIS 控制手势教程会话。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [Parameter(Mandatory)][ValidateSet('start', 'finish', 'skip', 'cancel')][string]$Action,
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'gesturePractice' -Body @{ id = $Id; action = $Action.ToLowerInvariant() } -DataDir $DataDir
}

# ---------------------------------------------------------------------------
# 媒体
# ---------------------------------------------------------------------------

function DotIsle-InvokeMediaAction {
    <# .SYNOPSIS 媒体控制：Toggle / Next / Previous / Seek（需 -Seconds）。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][ValidateSet('Toggle', 'Next', 'Previous', 'Seek')][string]$Action,
        [double]$Seconds,
        [string]$DataDir
    )
    $name = $Action.ToLowerInvariant()
    $body = [ordered]@{ action = $name }
    if ($PSBoundParameters.ContainsKey('Seconds')) { $body.seconds = $Seconds }
    if ($name -eq 'seek' -and -not $PSBoundParameters.ContainsKey('Seconds')) { throw 'Seek 需要 -Seconds。' }
    Invoke-DotIsleCommand -Name 'media' -Body $body -DataDir $DataDir
}

function DotIsle-AddFavoriteTrack {
    <# .SYNOPSIS 收藏当前播放的网易云音乐曲目；-NoInvoke 只读取信息不调用客户端。 #>
    [CmdletBinding()]
    param([switch]$NoInvoke, [string]$DataDir)
    Invoke-DotIsleCommand -Name 'favorite' -Body @{ invoke = (-not $NoInvoke) } -DataDir $DataDir
}

function DotIsle-EnableNeteaseSilent {
    <# .SYNOPSIS 查询/提示网易云静默进度同步的启动要求。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'neteaseEnableSilent' -DataDir $DataDir
}

function DotIsle-ShowPlaybackPreview {
    <# .SYNOPSIS 生成播放进度条预览图。-Options 可传 width、ink、rail、animate、bar、thumb、thumbOn、spin、glow。 #>
    [CmdletBinding()]
    param([hashtable]$Options = @{}, [string]$DataDir)
    Invoke-DotIsleCommand -Name 'playbackProgressPreview' -Body $Options -DataDir $DataDir
}

function DotIsle-ShowMusicLayoutPreview {
    <# .SYNOPSIS 生成音乐展开布局预览图。-Options 为布局配置对象。 #>
    [CmdletBinding()]
    param([hashtable]$Options = @{}, [string]$DataDir)
    Invoke-DotIsleCommand -Name 'musicLayoutPreview' -Body $Options -DataDir $DataDir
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
        [string]$DataDir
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
    Invoke-DotIsleCommand -Name 'timerCreate' -Body $body -DataDir $DataDir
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
        [string]$DataDir
    )
    $body = [ordered]@{ id = $Id; action = $Action }
    if ($PSBoundParameters.ContainsKey('Revision')) { $body.revision = $Revision }
    if ($PSBoundParameters.ContainsKey('CountUp')) { $body.countUp = [bool]$CountUp }
    foreach ($key in $Options.Keys) { $body[$key] = $Options[$key] }
    Invoke-DotIsleCommand -Name 'timerAction' -Body $body -DataDir $DataDir
}

function DotIsle-EditTimerWorkflow {
    <# .SYNOPSIS 编辑流程计时器的阶段列表。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [Parameter(Mandatory)][object[]]$Stages,
        [double]$Revision,
        [string]$DataDir
    )
    $body = [ordered]@{ id = $Id; stages = @($Stages) }
    if ($PSBoundParameters.ContainsKey('Revision')) { $body.revision = $Revision }
    Invoke-DotIsleCommand -Name 'timerWorkflowEdit' -Body $body -DataDir $DataDir
}

function DotIsle-SaveWorkflowTemplate {
    <# .SYNOPSIS 保存流程模板。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Name,
        [Parameter(Mandatory)][object[]]$Stages,
        [string]$Id,
        [string]$DataDir
    )
    $body = [ordered]@{ name = $Name; stages = @($Stages) }
    if ($PSBoundParameters.ContainsKey('Id')) { $body.id = $Id }
    Invoke-DotIsleCommand -Name 'workflowTemplateSave' -Body $body -DataDir $DataDir
}

function DotIsle-RemoveWorkflowTemplate {
    <# .SYNOPSIS 删除流程模板。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'workflowTemplateDelete' -Body @{ id = $Id } -DataDir $DataDir
}

function DotIsle-ResumeFocus {
    <# .SYNOPSIS 恢复锁屏时暂停的专注计时；省略参数时读取 state.focusResume。 #>
    [CmdletBinding()]
    param(
        [long]$Generation,
        [string[]]$Ids,
        [string]$DataDir
    )
    $hasGeneration = $PSBoundParameters.ContainsKey('Generation')
    $hasIds = $PSBoundParameters.ContainsKey('Ids')
    if ($hasGeneration -and $hasIds) {
        $resumeGeneration = $Generation
        $resumeIds = @($Ids)
    } else {
        $state = Invoke-DotIsleRequest -Method Get -Path '/api/v1/state' -DataDir $DataDir
        if (-not ($state.PSObject.Properties['focusResume']) -or -not $state.focusResume) { throw '当前没有待恢复的专注计时。' }
        $pending = $state.focusResume
        $resumeGeneration = $pending.generation
        if ($hasGeneration) { $resumeGeneration = $Generation }
        $resumeIds = @($pending.ids)
        if ($hasIds) { $resumeIds = @($Ids) }
    }
    $body = [ordered]@{ generation = $resumeGeneration; ids = [string[]]$resumeIds }
    Invoke-DotIsleCommand -Name 'focusResume' -Body $body -DataDir $DataDir
}

function DotIsle-DismissFocusResume {
    <# .SYNOPSIS 忽略待恢复的专注计时提示。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'focusResumeDismiss' -DataDir $DataDir
}

# ---------------------------------------------------------------------------
# 待办与快速提醒
# ---------------------------------------------------------------------------

function DotIsle-GetTodos {
    <# .SYNOPSIS 获取待办列表与今日日期。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'todos' -DataDir $DataDir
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
        [string]$DataDir
    )
    $body = [ordered]@{ id = $(if ($PSBoundParameters.ContainsKey('Id')) { $Id } else { '' }); title = $Title }
    if ($PSBoundParameters.ContainsKey('Content')) { $body.content = $Content }
    if ($PSBoundParameters.ContainsKey('Date')) { $body.date = $Date }
    if ($PSBoundParameters.ContainsKey('Time')) { $body.time = $Time }
    if ($PSBoundParameters.ContainsKey('Daily')) { $body.daily = [bool]$Daily }
    if ($PSBoundParameters.ContainsKey('Color')) { $body.color = $Color }
    Invoke-DotIsleCommand -Name 'todoSave' -Body $body -DataDir $DataDir
}

function DotIsle-RestoreTodo {
    <# .SYNOPSIS 恢复一条完整待办对象（需含 id、title 等字段）。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][hashtable]$Todo,
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'todoRestore' -Body $Todo -DataDir $DataDir
}

function DotIsle-CompleteTodo {
    <# .SYNOPSIS 标记待办完成；-NotCompleted 恢复为未完成。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [switch]$NotCompleted,
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'todoComplete' -Body @{ id = $Id; completed = (-not $NotCompleted) } -DataDir $DataDir
}

function DotIsle-RemoveTodo {
    <# .SYNOPSIS 删除待办。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'todoDelete' -Body @{ id = $Id } -DataDir $DataDir
}

function DotIsle-InvokeTodoSnooze {
    <# .SYNOPSIS 推迟待办提醒 10 或 60 分钟。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [ValidateSet(10, 60)][int]$Minutes = 10,
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'todoSnooze' -Body @{ id = $Id; minutes = $Minutes } -DataDir $DataDir
}

function DotIsle-TestQuickReminder {
    <# .SYNOPSIS 解析快速提醒文本（如“10分钟后 喝水”）并返回预览令牌。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Text,
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'quickReminderPreview' -Body @{ text = $Text } -DataDir $DataDir
}

function DotIsle-SaveQuickReminder {
    <# .SYNOPSIS 提交快速提醒预览；-ClientRequestId 用于幂等去重，默认使用令牌。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Token,
        [string]$ClientRequestId,
        [string]$DataDir
    )
    $request = $Token
    if ($PSBoundParameters.ContainsKey('ClientRequestId')) { $request = $ClientRequestId }
    Invoke-DotIsleCommand -Name 'quickReminderCommit' -Body @{ previewToken = $Token; clientRequestId = $request } -DataDir $DataDir
}

# ---------------------------------------------------------------------------
# 通知、提示与音效
# ---------------------------------------------------------------------------

function DotIsle-SwitchNotificationPause {
    <# .SYNOPSIS 切换通知暂停状态。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'toggleNotifications' -DataDir $DataDir
}

function DotIsle-ShowNotificationPreview {
    <# .SYNOPSIS 显示一条模拟通知。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'notificationPreview' -DataDir $DataDir
}

function DotIsle-GetNotificationSourceIcon {
    <# .SYNOPSIS 提取通知来源应用的 32px 图标（base64 PNG）。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$AppId,
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'notificationSourceIcon' -Body @{ appId = $AppId } -DataDir $DataDir
}

function DotIsle-ClearNotificationHistory {
    <# .SYNOPSIS 清除通知历史；省略 -Kind 清除全部。 #>
    [CmdletBinding()]
    param([string]$Kind = '', [string]$DataDir)
    Invoke-DotIsleCommand -Name 'historyClear' -Body @{ kind = $Kind } -DataDir $DataDir
}

function DotIsle-OpenNotificationHistory {
    <# .SYNOPSIS 激活通知历史对应的来源应用。 #>
    [CmdletBinding()]
    param([string]$Id, [string]$SourceId, [string]$DataDir)
    $body = [ordered]@{}
    if ($Id) { $body.id = $Id }
    if ($SourceId) { $body.sourceId = $SourceId }
    Invoke-DotIsleCommand -Name 'historyOpen' -Body $body -DataDir $DataDir
}

function DotIsle-PlaySoundPreview {
    <# .SYNOPSIS 试听通知音效；-Todo 试听待办音效。 #>
    [CmdletBinding()]
    param([switch]$Todo, [string]$DataDir)
    Invoke-DotIsleCommand -Name 'soundPreview' -Body @{ todo = [bool]$Todo } -DataDir $DataDir
}

function DotIsle-PlayDeviceSoundPreview {
    <# .SYNOPSIS 试听设备提示音效。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'deviceSoundPreview' -DataDir $DataDir
}

function DotIsle-ShowDevicePreview {
    <# .SYNOPSIS 显示设备连接提示预览；-Disconnected 显示断开样式。 #>
    [CmdletBinding()]
    param([string]$Kind = '', [switch]$Disconnected, [string]$DataDir)
    Invoke-DotIsleCommand -Name 'devicePreview' -Body @{ kind = $Kind; connected = (-not $Disconnected) } -DataDir $DataDir
}

function DotIsle-ShowOsdPreview {
    <# .SYNOPSIS 显示系统提示预览（Caps / Num / Mic / Touchpad）；-Off 显示关闭状态。 #>
    [CmdletBinding()]
    param(
        [ValidateSet('Caps', 'Num', 'Mic', 'Touchpad')][string]$Kind = 'Caps',
        [switch]$Off,
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'osdPreview' -Body @{ kind = $Kind.ToLowerInvariant(); on = (-not $Off) } -DataDir $DataDir
}

function DotIsle-SelectSound {
    <# .SYNOPSIS 选择音效类别使用的音效；-Source 为 Builtin 或 Custom。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Category,
        [string]$Kind,
        [ValidateSet('Builtin', 'Custom')][string]$Source = 'Builtin',
        [string]$DataDir
    )
    $normalizedSource = 'Builtin'
    if ($Source -eq 'Custom') { $normalizedSource = 'Custom' }
    $body = [ordered]@{ category = $Category; source = $normalizedSource }
    if ($PSBoundParameters.ContainsKey('Kind')) { $body.kind = $Kind }
    Invoke-DotIsleCommand -Name 'soundSelect' -Body $body -DataDir $DataDir
}

function DotIsle-ResetBuiltinSounds {
    <# .SYNOPSIS 恢复内置音效。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'resetBuiltinSounds' -DataDir $DataDir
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
        [string]$DataDir
    )
    $normalizedTrigger = 'enter'
    if ($Trigger -eq 'foregroundDaily') { $normalizedTrigger = 'foregroundDaily' }
    $body = [ordered]@{ name = $Name; message = $Message; executablePath = $ExecutablePath; trigger = $normalizedTrigger
        enabled = (-not $Disabled); cooldownMinutes = $CooldownMinutes; thresholdMinutes = $ThresholdMinutes }
    if ($PSBoundParameters.ContainsKey('Id')) { $body.id = $Id }
    if ($PSBoundParameters.ContainsKey('Revision')) { $body.revision = $Revision }
    Invoke-DotIsleCommand -Name 'appRuleSave' -Body $body -DataDir $DataDir
}

function DotIsle-InvokeAppRuleAction {
    <# .SYNOPSIS 操作应用提醒规则：Delete / Enable / Disable / DisableToday / SnoozeForeground10。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [Parameter(Mandatory)][ValidateSet('delete', 'enable', 'disable', 'disableToday', 'snoozeForeground10')][string]$Action,
        [double]$Revision,
        [string]$DataDir
    )
    $actionNames = @{ delete = 'delete'; enable = 'enable'; disable = 'disable'; disabletoday = 'disableToday'; snoozeforeground10 = 'snoozeForeground10' }
    $body = [ordered]@{ id = $Id; action = $actionNames[$Action.ToLowerInvariant()] }
    if ($PSBoundParameters.ContainsKey('Revision')) { $body.revision = $Revision }
    Invoke-DotIsleCommand -Name 'appRuleAction' -Body $body -DataDir $DataDir
}

function DotIsle-ClearAppRuleUsage {
    <# .SYNOPSIS 清除应用规则使用计数。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'appRuleClearUsage' -DataDir $DataDir
}

function DotIsle-GetForegroundInfo {
    <# .SYNOPSIS 获取当前前台窗口信息。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'foregroundInfo' -DataDir $DataDir
}

# ---------------------------------------------------------------------------
# 系统
# ---------------------------------------------------------------------------

function DotIsle-SwitchMicMute {
    <# .SYNOPSIS 切换麦克风静音。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'toggleMicMute' -DataDir $DataDir
}

function DotIsle-SetWidgetVolume {
    <# .SYNOPSIS 调节系统音量；-Step 为 0–10（5 表示不变），-Mute 切换静音。 #>
    [CmdletBinding()]
    param(
        [ValidateRange(0, 10)][int]$Step = 5,
        [switch]$Mute,
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'widgetVolume' -Body @{ step = $Step; mute = [bool]$Mute } -DataDir $DataDir
}

function DotIsle-SetWeatherCity {
    <# .SYNOPSIS 设置天气城市。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$City,
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'weatherSetCity' -Body @{ city = $City } -DataDir $DataDir
}

function DotIsle-UpdateWeatherLocation {
    <# .SYNOPSIS 按当前位置更新天气；可同时保存 -City。 #>
    [CmdletBinding()]
    param([string]$City, [string]$DataDir)
    $body = [ordered]@{}
    if ($City) { $body.city = $City }
    Invoke-DotIsleCommand -Name 'weatherLocate' -Body $body -DataDir $DataDir
}

function DotIsle-UpdateWeather {
    <# .SYNOPSIS 刷新天气数据；可同时指定 -City。 #>
    [CmdletBinding()]
    param([string]$City, [string]$DataDir)
    $body = [ordered]@{}
    if ($City) { $body.city = $City }
    Invoke-DotIsleCommand -Name 'weatherRefresh' -Body $body -DataDir $DataDir
}

function DotIsle-SaveDiagnostics {
    <# .SYNOPSIS 收集诊断信息（版本、进程、显示器、最近错误）并返回保存路径。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'collectLogs' -DataDir $DataDir
}

function DotIsle-SyncSystemState {
    <# .SYNOPSIS 立即重新同步显示器与硬件遥测。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'synchronize' -DataDir $DataDir
}

function DotIsle-ClearLastError {
    <# .SYNOPSIS 清除原生层记录的最近错误。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'clearError' -DataDir $DataDir
}

# ---------------------------------------------------------------------------
# 设置
# ---------------------------------------------------------------------------

function DotIsle-OpenSettings {
    <# .SYNOPSIS 打开控制中心；-Page 指定页面，-Action 支持 widgetConfigure / todoEdit。 #>
    [CmdletBinding()]
    param([string]$Page, [string]$Action, [string]$TargetId, [string]$DataDir)
    $body = [ordered]@{}
    if ($Page) { $body.page = $Page }
    if ($Action) { $body.action = $Action }
    if ($TargetId) { $body.id = $TargetId }
    Invoke-DotIsleCommand -Name 'settings' -Body $body -DataDir $DataDir
}

function DotIsle-OpenFocusSettings {
    <# .SYNOPSIS 打开控制中心的专注/计时页面。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'settingsFocus' -DataDir $DataDir
}

function DotIsle-UpdateSetting {
    <# .SYNOPSIS 修改一项设置；键名与类型见 state.settings 或原生默认设置。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Key,
        [Parameter(Mandatory)][AllowNull()][object]$Value,
        [string]$DataDir
    )
    $body = [ordered]@{ key = $Key; value = $Value }
    Invoke-DotIsleCommand -Name 'update' -Body $body -DataDir $DataDir
}

function DotIsle-ResetMotion {
    <# .SYNOPSIS 重置动效设置。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'resetMotion' -DataDir $DataDir
}

function DotIsle-ResetAppearance {
    <# .SYNOPSIS 重置外观设置（浮动、字号、紧凑宽度）。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'resetAppearance' -DataDir $DataDir
}

function DotIsle-ResetSettingsColors {
    <# .SYNOPSIS 重置控制中心强调色。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'resetSettingsColors' -DataDir $DataDir
}

function DotIsle-SwitchAutoStart {
    <# .SYNOPSIS 切换开机自启。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'toggleAutoStart' -DataDir $DataDir
}

# ---------------------------------------------------------------------------
# 扩展与插件
# ---------------------------------------------------------------------------

function DotIsle-EnableExtension {
    <# .SYNOPSIS 开关内置扩展：mail / widgets / quota / hydration / sedentary。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][ValidateSet('mail', 'widgets', 'quota', 'hydration', 'sedentary')][string]$Id,
        [switch]$Disabled,
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'extensionSetEnabled' -Body @{ id = $Id.ToLowerInvariant(); enabled = (-not $Disabled) } -DataDir $DataDir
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
        [string]$DataDir
    )
    $body = [ordered]@{ id = $Id.ToLowerInvariant() }
    if ($PSBoundParameters.ContainsKey('Disabled')) { $body.enabled = (-not $Disabled) }
    if ($PSBoundParameters.ContainsKey('Minutes')) { $body.minutes = $Minutes }
    if ($PSBoundParameters.ContainsKey('GoalMl')) { $body.goalMl = $GoalMl }
    if ($PSBoundParameters.ContainsKey('DailyGoalMl')) { $body.dailyGoalMl = $DailyGoalMl }
    if ($PSBoundParameters.ContainsKey('ServingMl')) { $body.servingMl = $ServingMl }
    Invoke-DotIsleCommand -Name 'reminderPluginConfigure' -Body $body -DataDir $DataDir
}

function DotIsle-AddHydration {
    <# .SYNOPSIS 记录一次饮水（按配置的份量累加今日饮水量）。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'hydrationRecord' -DataDir $DataDir
}

function DotIsle-SetAiQuotaConfig {
    <# .SYNOPSIS 按字段合并写入 AiQuotaMonitor 配置。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][hashtable]$Config,
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'aiQuotaConfigure' -Body $Config -DataDir $DataDir
}

function DotIsle-SyncAiQuota {
    <# .SYNOPSIS 立即刷新 AI 额度。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'aiQuotaRefresh' -DataDir $DataDir
}

function DotIsle-AddAiQuotaSource {
    <# .SYNOPSIS 新增或替换 AI 额度来源（需含 id、provider、site、name，可选 agent）。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][hashtable]$Source,
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'aiQuotaSourceAdd' -Body $Source -DataDir $DataDir
}

function DotIsle-RemoveAiQuotaSource {
    <# .SYNOPSIS 移除 AI 额度来源。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'aiQuotaSourceRemove' -Body @{ id = $Id } -DataDir $DataDir
}

function DotIsle-SetAiQuotaSourceAgent {
    <# .SYNOPSIS 设置额度来源的余额检测方式（agent）；省略 -Agent 清除。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$Agent,
        [string]$DataDir
    )
    $body = [ordered]@{ id = $Id }
    if ($PSBoundParameters.ContainsKey('Agent')) { $body.agent = $Agent }
    Invoke-DotIsleCommand -Name 'aiQuotaSourceTrigger' -Body $body -DataDir $DataDir
}

function DotIsle-InstallPlugin {
    <# .SYNOPSIS 导入本地插件目录。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Path,
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'pluginInstall' -Body @{ path = $Path } -DataDir $DataDir
}

function DotIsle-EnablePlugin {
    <# .SYNOPSIS 启用或（-Disabled）停用插件。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [switch]$Disabled,
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'pluginEnable' -Body @{ id = $Id; enabled = (-not $Disabled) } -DataDir $DataDir
}

function DotIsle-RemovePlugin {
    <# .SYNOPSIS 移除插件。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'pluginRemove' -Body @{ id = $Id } -DataDir $DataDir
}

function DotIsle-InvokePluginAction {
    <# .SYNOPSIS 调用插件按钮声明的动作；-Surface 为 island / overview / desktop。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$PluginId,
        [Parameter(Mandatory)][string]$ActionId,
        [ValidateSet('island', 'overview', 'desktop')][string]$Surface = 'island',
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'pluginActionInvoke' -Body @{ pluginId = $PluginId; surface = $Surface.ToLowerInvariant(); actionId = $ActionId } -DataDir $DataDir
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
        [string]$DataDir
    )
    $body = [ordered]@{ kind = $Kind }
    if ($PSBoundParameters.ContainsKey('Size')) { $body.size = $Size }
    if ($PSBoundParameters.ContainsKey('Config')) { $body.config = $Config }
    if ($PSBoundParameters.ContainsKey('Id')) { $body.id = $Id }
    foreach ($key in $Options.Keys) { $body[$key] = $Options[$key] }
    Invoke-DotIsleCommand -Name 'widgetAdd' -Body $body -DataDir $DataDir
}

function DotIsle-UpdateWidget {
    <# .SYNOPSIS 更新桌面组件；-ConfigPatch 合并进现有 config。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [hashtable]$Patch,
        [hashtable]$ConfigPatch,
        [hashtable]$Options = @{},
        [string]$DataDir
    )
    $body = [ordered]@{ id = $Id }
    if ($PSBoundParameters.ContainsKey('Patch')) { foreach ($key in $Patch.Keys) { $body[$key] = $Patch[$key] } }
    foreach ($key in $Options.Keys) { $body[$key] = $Options[$key] }
    if ($PSBoundParameters.ContainsKey('ConfigPatch')) { $body.configPatch = $ConfigPatch }
    Invoke-DotIsleCommand -Name 'widgetUpdate' -Body $body -DataDir $DataDir
}

function DotIsle-RemoveWidget {
    <# .SYNOPSIS 移除桌面组件。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'widgetRemove' -Body @{ id = $Id } -DataDir $DataDir
}

function DotIsle-OpenWidgetLauncher {
    <# .SYNOPSIS 启动 launcher 类型桌面组件的快捷入口。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Id,
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'widgetLaunch' -Body @{ id = $Id } -DataDir $DataDir
}

function DotIsle-SetOverviewWidget {
    <# .SYNOPSIS 添加或更新概览组件。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Kind,
        [hashtable]$Config = @{},
        [string]$Id,
        [string]$DataDir
    )
    $body = [ordered]@{ kind = $Kind; config = $Config }
    if ($PSBoundParameters.ContainsKey('Id')) { $body.id = $Id }
    Invoke-DotIsleCommand -Name 'overviewWidgetSet' -Body $body -DataDir $DataDir
}

function DotIsle-RemoveOverviewWidget {
    <# .SYNOPSIS 移除概览组件（按 -Id 或 -Kind）。 #>
    [CmdletBinding()]
    param([string]$Id, [string]$Kind, [string]$DataDir)
    $body = [ordered]@{}
    if ($Id) { $body.id = $Id }
    if ($Kind) { $body.kind = $Kind }
    Invoke-DotIsleCommand -Name 'overviewWidgetRemove' -Body $body -DataDir $DataDir
}

# ---------------------------------------------------------------------------
# 更新
# ---------------------------------------------------------------------------

function DotIsle-SetUpdateChannel {
    <# .SYNOPSIS 切换更新渠道：stable 或 beta。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][ValidateSet('stable', 'beta')][string]$Channel,
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'updateChannel' -Body $Channel.ToLowerInvariant() -DataDir $DataDir
}

function DotIsle-SetUpdateSource {
    <# .SYNOPSIS 切换更新源：gitcode、gitee 或 github。 #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][ValidateSet('gitcode', 'gitee', 'github')][string]$Source,
        [string]$DataDir
    )
    Invoke-DotIsleCommand -Name 'updateSource' -Body $Source.ToLowerInvariant() -DataDir $DataDir
}

function DotIsle-SearchSoftwareUpdate {
    <# .SYNOPSIS 检查点屿更新。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'updateCheck' -DataDir $DataDir
}

function DotIsle-StartUpdateDownload {
    <# .SYNOPSIS 开始下载更新。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'updateDownload' -DataDir $DataDir
}

function DotIsle-StopUpdate {
    <# .SYNOPSIS 取消更新下载。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'updateCancel' -DataDir $DataDir
}

function DotIsle-GetUpdateReleaseNotes {
    <# .SYNOPSIS 获取当前版本的发行说明。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'updateReview' -DataDir $DataDir
}

function DotIsle-InstallUpdate {
    <# .SYNOPSIS 安装已下载的更新并退出当前进程。 #>
    [CmdletBinding()]
    param([string]$DataDir)
    Invoke-DotIsleCommand -Name 'updateInstall' -DataDir $DataDir
}

Export-ModuleMember -Function @(
    'DotIsle-PushMsg', 'DotIsle-RemoveMsg', 'DotIsle-GetStatus', 'DotIsle-GetState',
    'DotIsle-GetCapabilities', 'DotIsle-GetCommands', 'DotIsle-InvokeCommand', 'DotIsle-WaitAction',
    'DotIsle-WaitState', 'DotIsle-SetIslandState', 'DotIsle-ExpandIsland', 'DotIsle-SelectIslandComponent',
    'DotIsle-SwitchIslandComponent', 'DotIsle-ClearIslandNotice', 'DotIsle-ShowIslandPreview',
    'DotIsle-SetPersistentConfig', 'DotIsle-InvokeGesturePractice', 'DotIsle-InvokeMediaAction',
    'DotIsle-AddFavoriteTrack', 'DotIsle-EnableNeteaseSilent', 'DotIsle-ShowPlaybackPreview',
    'DotIsle-ShowMusicLayoutPreview', 'DotIsle-NewTimer', 'DotIsle-InvokeTimerAction',
    'DotIsle-EditTimerWorkflow', 'DotIsle-SaveWorkflowTemplate', 'DotIsle-RemoveWorkflowTemplate',
    'DotIsle-ResumeFocus', 'DotIsle-DismissFocusResume', 'DotIsle-GetTodos', 'DotIsle-SaveTodo',
    'DotIsle-RestoreTodo', 'DotIsle-CompleteTodo', 'DotIsle-RemoveTodo', 'DotIsle-InvokeTodoSnooze',
    'DotIsle-TestQuickReminder', 'DotIsle-SaveQuickReminder', 'DotIsle-SwitchNotificationPause',
    'DotIsle-ShowNotificationPreview', 'DotIsle-GetNotificationSourceIcon', 'DotIsle-ClearNotificationHistory',
    'DotIsle-OpenNotificationHistory', 'DotIsle-PlaySoundPreview', 'DotIsle-PlayDeviceSoundPreview',
    'DotIsle-ShowDevicePreview', 'DotIsle-ShowOsdPreview', 'DotIsle-SelectSound',
    'DotIsle-ResetBuiltinSounds', 'DotIsle-SaveAppRule', 'DotIsle-InvokeAppRuleAction',
    'DotIsle-ClearAppRuleUsage', 'DotIsle-GetForegroundInfo', 'DotIsle-SwitchMicMute',
    'DotIsle-SetWidgetVolume', 'DotIsle-SetWeatherCity', 'DotIsle-UpdateWeatherLocation',
    'DotIsle-UpdateWeather', 'DotIsle-SaveDiagnostics', 'DotIsle-SyncSystemState', 'DotIsle-ClearLastError',
    'DotIsle-OpenSettings', 'DotIsle-OpenFocusSettings', 'DotIsle-UpdateSetting', 'DotIsle-ResetMotion',
    'DotIsle-ResetAppearance', 'DotIsle-ResetSettingsColors', 'DotIsle-SwitchAutoStart',
    'DotIsle-EnableExtension', 'DotIsle-SetReminderPlugin', 'DotIsle-AddHydration',
    'DotIsle-SetAiQuotaConfig', 'DotIsle-SyncAiQuota', 'DotIsle-AddAiQuotaSource',
    'DotIsle-RemoveAiQuotaSource', 'DotIsle-SetAiQuotaSourceAgent', 'DotIsle-InstallPlugin',
    'DotIsle-EnablePlugin', 'DotIsle-RemovePlugin', 'DotIsle-InvokePluginAction', 'DotIsle-AddWidget',
    'DotIsle-UpdateWidget', 'DotIsle-RemoveWidget', 'DotIsle-OpenWidgetLauncher', 'DotIsle-SetOverviewWidget',
    'DotIsle-RemoveOverviewWidget', 'DotIsle-SetUpdateChannel', 'DotIsle-SetUpdateSource',
    'DotIsle-SearchSoftwareUpdate', 'DotIsle-StartUpdateDownload', 'DotIsle-StopUpdate',
    'DotIsle-GetUpdateReleaseNotes', 'DotIsle-InstallUpdate'
)
