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
AppName=点屿 DotIsle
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
DisableWelcomePage=no
DisableDirPage=no
DisableProgramGroupPage=yes
UninstallDisplayIcon={app}\LyricIsland.exe
UninstallDisplayName=点屿 DotIsle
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
Name: chinese; MessagesFile: "ChineseSimplified.isl"

[Tasks]
Name: desktopicon; Description: "创建桌面快捷方式"; Flags: unchecked

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Excludes: "Portable.json,Installed.json,Data\*,Logs\*,unins000.*"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\点屿"; Filename: "{app}\LyricIsland.exe"
Name: "{group}\卸载点屿"; Filename: "{uninstallexe}"
Name: "{autodesktop}\点屿"; Filename: "{app}\LyricIsland.exe"; Tasks: desktopicon

[InstallDelete]
; 清理旧版残留二进制，避免跨架构升级冲突（保留用户 Data 数据目录）
Type: files; Name: "{app}\LyricIsland.Settings.exe"
Type: files; Name: "{app}\lyric-island-settings.exe"
Type: files; Name: "{app}\LyricIsland.Updater.exe"
Type: files; Name: "{app}\dotisle_settings.dll"
Type: files; Name: "{app}\e_sqlite3.dll"
Type: files; Name: "{app}\island_poc.exe"

[Run]
Filename: "{app}\LyricIsland.exe"; Description: "启动点屿"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
Type: files; Name: "{app}\Installed.json"
Type: files; Name: "{app}\Portable.json"
Type: filesandordirs; Name: "{app}\Logs"
Type: filesandordirs; Name: "{app}\Cache"
Type: filesandordirs; Name: "{app}\Modules"

[Code]
var
  ShouldPurgeUserData: Boolean;

procedure KillDotIsleProcesses();
var
  ResultCode: Integer;
  TaskKillExe: String;
begin
  TaskKillExe := ExpandConstant('{sys}\taskkill.exe');
  // 使用 /F /T 强制终止整棵进程树（包含隐藏控制中心、--desktop-host 桌面小组件宿主、--lyrics-worker 等），避免文件锁与残留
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
begin
  // 始终清除开机自启项，防止卸载后系统残留无效自启条目
  RegDeleteValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'DotIsle');
  RegDeleteValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'LyricIsland');
  RegDeleteValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', '点屿');
  if PurgeAppKeys then
  begin
    RegDeleteKeyIncludingSubkeys(HKCU, 'Software\DotIsle');
    RegDeleteKeyIncludingSubkeys(HKCU, 'Software\LyricIsland');
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  // 覆盖升级安装前先结束运行中的点屿整棵进程树，防止 DLL 被锁死
  KillDotIsleProcesses();
  Result := '';
end;

function InitializeUninstall(): Boolean;
begin
  ShouldPurgeUserData := True;
  // 卸载启动即终止全部相关进程，确保所有文件与数据目录均可干净删除
  KillDotIsleProcesses();
  if not UninstallSilent then
  begin
    ShouldPurgeUserData :=
      MsgBox(
        '是否同时彻底清除点屿的所有个人数据、配置、缓存、日志与旧版残留目录？' + #13#10 + #13#10 +
        '• 选择“是”（推荐）：彻底卸载，不留任何配置、数据与注册表残留。' + #13#10 +
        '• 选择“否”：仅移除程序文件，保留用户配置以便日后重装恢复。',
        mbConfirmation,
        MB_YESNO or MB_DEFBUTTON1
      ) = IDYES;
  end;
  Result := True;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  AppDir: String;
begin
  if CurUninstallStep = usUninstall then
  begin
    // 二次兜底终止进程，防止卸载确认期间被外部任务重新拉起
    KillDotIsleProcesses();
    CleanupAutoStartAndRegistry(ShouldPurgeUserData);
    CleanupTempArtifacts();
  end
  else if CurUninstallStep = usPostUninstall then
  begin
    AppDir := ExpandConstant('{app}');
    if ShouldPurgeUserData then
    begin
      // 彻底清理全部用户数据、旧版数据、缓存与安装目录残留
      DelTree(ExpandConstant('{userappdata}\DotIsle'), True, True, True);
      DelTree(ExpandConstant('{localappdata}\DotIsle'), True, True, True);
      DelTree(ExpandConstant('{userappdata}\LyricIsland'), True, True, True);
      DelTree(ExpandConstant('{localappdata}\LyricIsland'), True, True, True);
      DelTree(AppDir + '\Data', True, True, True);
      DelTree(AppDir + '\Logs', True, True, True);
      DelTree(AppDir + '\Cache', True, True, True);
      DelTree(AppDir + '\Modules', True, True, True);
      DeleteFile(AppDir + '\Installed.json');
      DeleteFile(AppDir + '\Portable.json');
      // 清除安装目录自身任何剩余残余文件与空目录
      DelTree(AppDir, True, True, True);
    end
    else
    begin
      // 即使选择保留用户数据，仍尝试移除空安装目录
      RemoveDir(AppDir);
    end;
  end;
end;
