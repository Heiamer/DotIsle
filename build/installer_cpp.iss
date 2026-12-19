#ifndef AppVersion
  #define AppVersion "5.6.3"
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
CloseApplicationsFilter=LyricIsland.exe,DotIsle.Center.Native.exe,LyricIsland.Center.exe,DotIsle.Updater.exe,LyricIsland.Updater.exe,LyricIsland.Settings.exe
RestartApplications=no
SetupLogging=yes
LanguageDetectionMethod=uilanguage

[Languages]
Name: english; MessagesFile: "compiler:Default.isl"
Name: chinese; MessagesFile: "ChineseSimplified.isl"

[CustomMessages]
english.CreateDesktopIcon=Create a desktop shortcut
chinese.CreateDesktopIcon=创建桌面快捷方式
english.ShortcutName=DotIsle
chinese.ShortcutName=点屿
english.UninstallShortcutName=Uninstall DotIsle
chinese.UninstallShortcutName=卸载点屿
english.LaunchApp=Launch DotIsle
chinese.LaunchApp=启动点屿

[Tasks]
Name: desktopicon; Description: "{cm:CreateDesktopIcon}"; Flags: unchecked

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Excludes: "Portable.json,Installed.json,Data\*,Logs\*,unins000.*"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\{cm:ShortcutName}"; Filename: "{app}\LyricIsland.exe"
Name: "{group}\{cm:UninstallShortcutName}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{cm:ShortcutName}"; Filename: "{app}\LyricIsland.exe"; Tasks: desktopicon

[InstallDelete]
; 清理旧版残留二进制，避免跨架构升级冲突（保留用户 Data 数据目录）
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
