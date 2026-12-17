@{
    RootModule        = 'DotIsle.psm1'
    ModuleVersion     = '5.6.2'
    GUID              = 'b6f0c3a2-7d4e-4c1a-9f2b-5a8e1d3c7f40'
    Author            = 'DotIsle'
    CompanyName       = 'DotIsle'
    Copyright         = '(c) DotIsle'
    Description       = '点屿本地 HTTP API 的 PowerShell 模块，覆盖全部公开功能，版本与 DotIsle 主程序保持一致。'
    PowerShellVersion = '5.1'
    FunctionsToExport = @(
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
    CmdletsToExport   = @()
    VariablesToExport = @()
    AliasesToExport   = @()
}
