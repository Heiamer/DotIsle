#ifndef AppVersion
  #define AppVersion "6.0.0"
#endif
#ifndef AppId
  #define AppId "DotIsle"
#endif
#ifndef OutputBase
  #define OutputBase "DotIsle-" + AppVersion + "-Setup"
#endif

[Setup]
AppId={#AppId}
AppName=DotIsle
AppVersion={#AppVersion}
AppPublisher=Heiamer
AppPublisherURL=https://github.com/Heiamer/DotIsle
AppSupportURL=https://github.com/Heiamer/DotIsle/issues
DefaultDirName={localappdata}\Programs\DotIsle
DefaultGroupName=DotIsle
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
WizardStyle=modern
ShowLanguageDialog=auto
DisableWelcomePage=no
DisableDirPage=no
DisableProgramGroupPage=yes
UninstallDisplayIcon={app}\LyricIsland.exe
UninstallDisplayName={cm:AppDisplayName}
SetupIconFile=..\Assets\LyricIsland-v3.ico
OutputDir={#OutputDir}
OutputBaseFilename={#OutputBase}
Compression=lzma2/ultra64
LZMANumBlockThreads=1
SolidCompression=yes
CloseApplications=yes
CloseApplicationsFilter=LyricIsland.exe,LyricIsland.Center.exe,DotIsle.Updater.exe,LyricIsland.Updater.exe,LyricIsland.Settings.exe
RestartApplications=no
SetupLogging=yes

[Languages]
Name: "chinese"; MessagesFile: "ChineseSimplified.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[CustomMessages]
chinese.AppDisplayName=点屿 DotIsle
english.AppDisplayName=DotIsle
chinese.ShortcutAppName=点屿
english.ShortcutAppName=DotIsle
chinese.ShortcutUninstallName=卸载点屿
english.ShortcutUninstallName=Uninstall DotIsle
chinese.TaskDesktopIcon=创建桌面快捷方式
english.TaskDesktopIcon=Create a desktop shortcut
chinese.LaunchApp=启动点屿
english.LaunchApp=Launch DotIsle
chinese.UninstallRemoveDataPrompt=是否同时删除点屿 DotIsle 的本地配置与数据目录？%n(%1)%n%n选择“否”将保留您的设置、歌词缓存和历史记录，以便日后重新安装时继续使用。
english.UninstallRemoveDataPrompt=Do you also want to remove DotIsle's local configuration and data directory?%n(%1)%n%nChoose "No" to keep your settings, lyric cache, and history for future reinstallation.

[Tasks]
Name: desktopicon; Description: "{cm:TaskDesktopIcon}"; Flags: unchecked

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Excludes: "Portable.json,Installed.json,Data\*,Logs\*,unins000.*"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\{cm:ShortcutAppName}"; Filename: "{app}\LyricIsland.exe"
Name: "{group}\{cm:ShortcutUninstallName}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{cm:ShortcutAppName}"; Filename: "{app}\LyricIsland.exe"; Tasks: desktopicon

[InstallDelete]
; Clean up legacy binaries to avoid cross-architecture upgrade conflicts (preserve user Data directory)
Type: files; Name: "{app}\LyricIsland.Settings.exe"
Type: files; Name: "{app}\lyric-island-settings.exe"
Type: files; Name: "{app}\LyricIsland.Updater.exe"
Type: files; Name: "{app}\dotisle_settings.dll"
Type: files; Name: "{app}\e_sqlite3.dll"
Type: files; Name: "{app}\island_poc.exe"

[Run]
Filename: "{app}\LyricIsland.exe"; Description: "{cm:LaunchApp}"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
Type: files; Name: "{app}\Installed.json"
Type: files; Name: "{app}\Portable.json"
Type: filesandordirs; Name: "{app}\Logs"
Type: filesandordirs; Name: "{app}\Cache"
Type: filesandordirs; Name: "{app}\Modules"

[Code]
var
  ShouldPurgeUserData: Boolean;

function HasUninstallSwitch(const SwitchName: String): Boolean;
var
  I: Integer;
begin
  Result := False;
  for I := 1 to ParamCount do
  begin
    if CompareText(ParamStr(I), SwitchName) = 0 then
    begin
      Result := True;
      Exit;
    end;
  end;
end;

procedure KillDotIsleProcesses();
var
  ResultCode: Integer;
  TaskKillExe: String;
begin
  TaskKillExe := ExpandConstant('{sys}\taskkill.exe');
  // Use /F /T to terminate the full process tree (including hidden center, --desktop-host, --lyrics-worker) to avoid file locks.
  Exec(TaskKillExe, '/F /T /IM LyricIsland.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Exec(TaskKillExe, '/F /T /IM LyricIsland.Center.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Exec(TaskKillExe, '/F /T /IM DotIsle.Updater.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Exec(TaskKillExe, '/F /T /IM LyricIsland.Updater.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Exec(TaskKillExe, '/F /T /IM LyricIsland.Settings.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Exec(TaskKillExe, '/F /T /IM lyric-island-settings.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Sleep(350);
end;

procedure CleanupTempArtifacts();
var
  TempDir: String;
  FindRec: TFindRec;
  FullPath: String;
begin
  TempDir := ExpandConstant('{localappdata}\Temp');
  if FindFirst(TempDir + '\dotisle-*', FindRec) then
  begin
    try
      repeat
        FullPath := TempDir + '\' + FindRec.Name;
        if (FindRec.Attributes and FILE_ATTRIBUTE_DIRECTORY) <> 0 then
          DelTree(FullPath, True, True, True)
        else
          DeleteFile(FullPath);
      until not FindNext(FindRec);
    finally
      FindClose(FindRec);
    end;
  end;
  if FindFirst(TempDir + '\DotIsle*', FindRec) then
  begin
    try
      repeat
        FullPath := TempDir + '\' + FindRec.Name;
        if (FindRec.Attributes and FILE_ATTRIBUTE_DIRECTORY) <> 0 then
          DelTree(FullPath, True, True, True)
        else
          DeleteFile(FullPath);
      until not FindNext(FindRec);
    finally
      FindClose(FindRec);
    end;
  end;
end;

procedure CleanupAutoStartAndRegistry(PurgeAppKeys: Boolean);
const
  RunKey = 'Software\Microsoft\Windows\CurrentVersion\Run';
begin
  // Always clean up startup entries to prevent stale autostart items after uninstall.
  RegDeleteValue(HKEY_CURRENT_USER, RunKey, 'DotIsle');
  RegDeleteValue(HKEY_CURRENT_USER, RunKey, 'LyricIsland');
  RegDeleteValue(HKEY_CURRENT_USER, RunKey, Chr($70B9) + Chr($5C7F));
  if PurgeAppKeys then
  begin
    RegDeleteKeyIncludingSubkeys(HKEY_CURRENT_USER, 'Software\DotIsle');
    RegDeleteKeyIncludingSubkeys(HKEY_CURRENT_USER, 'Software\LyricIsland');
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  // Terminate running DotIsle processes before upgrade installation to avoid locked DLLs.
  KillDotIsleProcesses();
  Result := '';
end;

function InitializeUninstall(): Boolean;
var
  DataDir: String;
begin
  // Terminate all related processes at uninstall start so files and data dirs are unlocked.
  KillDotIsleProcesses();
  DataDir := ExpandConstant('{userappdata}\DotIsle');
  if HasUninstallSwitch('/KEEPDATA') then
  begin
    ShouldPurgeUserData := False;
  end
  else if HasUninstallSwitch('/PURGEDATA') or HasUninstallSwitch('/REMOVEDATA') then
  begin
    ShouldPurgeUserData := True;
  end
  else if UninstallSilent then
  begin
    // Silent uninstall preserves user data by default unless /PURGEDATA or /REMOVEDATA is explicitly specified.
    ShouldPurgeUserData := False;
  end
  else
  begin
    ShouldPurgeUserData :=
      SuppressibleMsgBox(
        FmtMessage(CustomMessage('UninstallRemoveDataPrompt'), [DataDir]),
        mbConfirmation,
        MB_YESNO or MB_DEFBUTTON2,
        IDNO
      ) = IDYES;
  end;
  Result := True;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  AppDir: String;
  DataDir: String;
begin
  if CurUninstallStep = usUninstall then
  begin
    // Second-chance process termination in case a process was restarted during confirmation.
    KillDotIsleProcesses();
    CleanupAutoStartAndRegistry(ShouldPurgeUserData);
    CleanupTempArtifacts();
  end
  else if CurUninstallStep = usPostUninstall then
  begin
    AppDir := ExpandConstant('{app}');
    DataDir := ExpandConstant('{userappdata}\DotIsle');
    if ShouldPurgeUserData then
    begin
      // Thoroughly clean user data, legacy data, caches, and remaining install directory artifacts.
      DelTree(DataDir, True, True, True);
      DelTree(ExpandConstant('{localappdata}\DotIsle'), True, True, True);
      DelTree(ExpandConstant('{userappdata}\LyricIsland'), True, True, True);
      DelTree(ExpandConstant('{localappdata}\LyricIsland'), True, True, True);
      DelTree(AppDir + '\Data', True, True, True);
      DelTree(AppDir + '\Logs', True, True, True);
      DelTree(AppDir + '\Cache', True, True, True);
      DelTree(AppDir + '\Modules', True, True, True);
      DeleteFile(AppDir + '\Installed.json');
      DeleteFile(AppDir + '\Portable.json');
      DelTree(AppDir, True, True, True);
    end
    else
    begin
      // Even when preserving user data, attempt to remove the empty install directory.
      RemoveDir(AppDir);
    end;
  end;
end;
