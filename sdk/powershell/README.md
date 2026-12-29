# DotIsle PowerShell SDK (6.0.2)

版本号与 DotIsle 主程序保持一致，兼容 Windows PowerShell 5.1 与 PowerShell 7+，覆盖点屿本地 API 的全部公开功能。

```powershell
Import-Module .\sdk\powershell\DotIsle\DotIsle.psd1 -Force -DisableNameChecking
DotIsle-PushMsg -Title '构建完成' -Detail '8 个任务通过' -Id 'demo.build' `
    -Icon check -Progress 1 -Link 'C:\Projects\demo' -Options '打开目录','知道了'
$action = DotIsle-WaitAction -Id 'demo.build' -TimeoutSeconds 60
if ($action) { "选择了 $($action.index): $($action.option)" }
DotIsle-RemoveMsg -Id 'demo.build'
```

> 函数统一以 `DotIsle-` 开头，PowerShell 会把前缀当作动词并提示“未批准的动词”警告；导入时加 `-DisableNameChecking` 即可关闭该提示。

所有函数支持 `-DataDir` 指定数据目录；省略时依次查找 `DOTISLE_DATA` 与 `%APPDATA%\DotIsle\V3\api-endpoint.json`。显式传入 `-Portable` 时，最后再查找当前工作目录中的 `.\Data\api-endpoint.json`。`DotIsle-GetCommands` 返回能力表中的全部公开命令，`DotIsle-InvokeCommand -Name <命令> -Value <值>` 可直接调用任意公开命令。

## 函数一览

| 分组 | 函数 |
| --- | --- |
| 通用 | `DotIsle-GetCapabilities` `DotIsle-GetCommands` `DotIsle-GetStatus` `DotIsle-GetState` `DotIsle-InvokeCommand` `DotIsle-WaitState` |
| 展示条目 | `DotIsle-PushMsg`（`-Icon` / `-Progress` / `-Indeterminate` / `-Link` / `-Options`）`DotIsle-RemoveMsg` `DotIsle-WaitAction` |
| 灵动岛 | `DotIsle-SetIslandState` `DotIsle-ExpandIsland` `DotIsle-SelectIslandComponent` `DotIsle-SwitchIslandComponent` `DotIsle-ClearIslandNotice` `DotIsle-ShowIslandPreview` `DotIsle-SetPersistentConfig` `DotIsle-InvokeGesturePractice` `DotIsle-ShowMonitorIdentify` |
| 媒体 | `DotIsle-InvokeMediaAction` `DotIsle-AddFavoriteTrack` `DotIsle-EnableNeteaseSilent` `DotIsle-ShowPlaybackPreview` |
| 计时 / 专注 | `DotIsle-NewTimer` `DotIsle-InvokeTimerAction` `DotIsle-EditTimerWorkflow` `DotIsle-SaveWorkflowTemplate` `DotIsle-RemoveWorkflowTemplate` `DotIsle-ResumeFocus` `DotIsle-DismissFocusResume` |
| 待办 / 快速提醒 | `DotIsle-GetTodos` `DotIsle-SaveTodo` `DotIsle-RestoreTodo` `DotIsle-CompleteTodo` `DotIsle-RemoveTodo` `DotIsle-InvokeTodoSnooze` `DotIsle-TestQuickReminder` `DotIsle-SaveQuickReminder` |
| 通知 / 提示 / 音效 | `DotIsle-SwitchNotificationPause` `DotIsle-ShowNotificationPreview` `DotIsle-GetNotificationSourceIcon` `DotIsle-ClearNotificationHistory` `DotIsle-OpenNotificationHistory` `DotIsle-PlaySoundPreview` `DotIsle-PlayDeviceSoundPreview` `DotIsle-ShowDevicePreview` `DotIsle-ShowOsdPreview` `DotIsle-SelectSound` `DotIsle-ResetBuiltinSounds` `DotIsle-SaveAppRule` `DotIsle-InvokeAppRuleAction` `DotIsle-ClearAppRuleUsage` `DotIsle-GetForegroundInfo` |
| 系统 | `DotIsle-SwitchMicMute` `DotIsle-SetWidgetVolume` `DotIsle-SetWeatherCity` `DotIsle-UpdateWeatherLocation` `DotIsle-UpdateWeather` `DotIsle-SaveDiagnostics` `DotIsle-SyncSystemState` `DotIsle-ClearLastError` |
| 设置 | `DotIsle-OpenSettings` `DotIsle-OpenFocusSettings` `DotIsle-UpdateSetting` `DotIsle-ResetMotion` `DotIsle-ResetAppearance` `DotIsle-ResetSettingsColors` `DotIsle-SwitchAutoStart` |
| 扩展 / 插件 | `DotIsle-EnableExtension` `DotIsle-SetReminderPlugin` `DotIsle-AddHydration` `DotIsle-SetAiQuotaConfig` `DotIsle-SyncAiQuota` `DotIsle-AddAiQuotaSource` `DotIsle-RemoveAiQuotaSource` `DotIsle-SetAiQuotaSourceAgent` `DotIsle-InstallPlugin` `DotIsle-EnablePlugin` `DotIsle-RemovePlugin` `DotIsle-InvokePluginAction` |
| 组件 | `DotIsle-AddWidget` `DotIsle-UpdateWidget` `DotIsle-RemoveWidget` `DotIsle-OpenWidgetLauncher` `DotIsle-SetOverviewWidget` `DotIsle-RemoveOverviewWidget` |
| 更新 | `DotIsle-SetUpdateChannel` `DotIsle-SetUpdateSource` `DotIsle-SearchSoftwareUpdate` `DotIsle-StartUpdateDownload` `DotIsle-StopUpdate` `DotIsle-GetUpdateReleaseNotes` `DotIsle-InstallUpdate` |

```powershell
DotIsle-InvokeMediaAction -Action Next
DotIsle-NewTimer -Mode countdown -Name '构建计时' -Duration 300 -StartPaused
DotIsle-SaveTodo -Title '同步构建结果' -Date '2026-12-18' -Time '09:30'
DotIsle-UpdateSetting -Key SettingsTheme -Value Dark
DotIsle-SetWeatherCity -City '上海'
DotIsle-SetUpdateChannel -Channel stable
```
