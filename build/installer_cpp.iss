#ifndef AppVersion
  #define AppVersion "5.6.4"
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

[Code]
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

procedure RemoveAutoStartEntries();
const
  RunKey = 'Software\Microsoft\Windows\CurrentVersion\Run';
begin
  RegDeleteValue(HKEY_CURRENT_USER, RunKey, 'DotIsle');
  RegDeleteValue(HKEY_CURRENT_USER, RunKey, 'LyricIsland');
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  DataDir: String;
  ShouldPurgeData: Boolean;
begin
  if CurUninstallStep = usUninstall then
  begin
    RemoveAutoStartEntries();
  end
  else if CurUninstallStep = usPostUninstall then
  begin
    DataDir := ExpandConstant('{userappdata}\DotIsle');
    if not DirExists(DataDir) then
      Exit;

    if HasUninstallSwitch('/KEEPDATA') then
    begin
      ShouldPurgeData := False;
    end
    else if HasUninstallSwitch('/PURGEDATA') or HasUninstallSwitch('/REMOVEDATA') then
    begin
      ShouldPurgeData := True;
    end
    else if UninstallSilent then
    begin
      // Silent uninstall preserves user data by default unless /PURGEDATA or /REMOVEDATA is explicitly specified.
      ShouldPurgeData := False;
    end
    else
    begin
      ShouldPurgeData :=
        SuppressibleMsgBox(
          FmtMessage(CustomMessage('UninstallRemoveDataPrompt'), [DataDir]),
          mbConfirmation,
          MB_YESNO or MB_DEFBUTTON2,
          IDNO
        ) = IDYES;
    end;

    if ShouldPurgeData then
    begin
      DelTree(DataDir, True, True, True);
    end;
  end;
end;
