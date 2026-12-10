; FolderMenu installer (Inno Setup 6).
;
;   make-installer.bat          builds bin\FolderMenu.exe, then this script
;   -> dist\FolderMenu-Setup-<version>.exe
;
; Per-user install, no administrator rights: FolderMenu keeps FolderMenu.ini
; next to its exe, so it has to live in a folder the user can write to.

#define Exe "..\bin\FolderMenu.exe"
#define FullVersion GetVersionNumbersString(Exe)
; "0.2.0.0" -> "0.2.0"
#define AppVersion Copy(FullVersion, 1, RPos(".", FullVersion) - 1)

[Setup]
AppId={{6B0F6E52-3C1B-4B7E-9A55-4E0E6C1D8F21}
AppName=FolderMenu
AppVersion={#AppVersion}
AppVerName=FolderMenu {#AppVersion}
AppPublisher=FolderMenu
AppPublisherURL=https://github.com/kosherplay-betatester/Folder_Menu
AppSupportURL=https://github.com/kosherplay-betatester/Folder_Menu/issues
VersionInfoVersion={#FullVersion}
PrivilegesRequired=lowest
DefaultDirName={localappdata}\Programs\FolderMenu
DisableProgramGroupPage=yes
DisableReadyPage=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
OutputDir=..\dist
OutputBaseFilename=FolderMenu-Setup-{#AppVersion}
SetupIconFile=..\res\FolderMenu.ico
UninstallDisplayIcon={app}\FolderMenu.exe
UninstallDisplayName=FolderMenu
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
; The running copy is stopped by the code below, not by the Restart Manager.
CloseApplications=no

[Tasks]
Name: "startup"; Description: "Start FolderMenu when I sign in (menus open instantly)"

[Files]
Source: "{#Exe}"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\README.md"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
; Not inside {userprograms}\FolderMenu: that folder holds the taskbar shortcuts
; the settings window creates.
Name: "{userprograms}\FolderMenu Settings"; Filename: "{app}\FolderMenu.exe"; Comment: "Choose the folders of the menu"

[Registry]
; Same value the "Start FolderMenu when I sign in" checkbox in the settings
; window writes. Removed on uninstall by the code below.
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "FolderMenu"; ValueData: """{app}\FolderMenu.exe"" /resident"; Tasks: startup

[Run]
; No arguments: start in the background (tray icon) and open the settings window.
; A silent install starts nothing (a process left running would block tools
; that wait for the installer's whole process tree); FolderMenu then starts at
; the next sign-in or on the first click on one of its shortcuts.
Filename: "{app}\FolderMenu.exe"; Description: "Start FolderMenu and choose folders"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
Type: files; Name: "{app}\FolderMenu.ini"
; The taskbar shortcuts made in the settings window; they point at the removed exe.
Type: filesandordirs; Name: "{userprograms}\FolderMenu"

[Code]
const
  WM_CLOSE = $0010;
  RunKey = 'Software\Microsoft\Windows\CurrentVersion\Run';
  SettingsTitle = 'FolderMenu settings';

// Stops whatever copy of FolderMenu is running (any copy can ask the
// background instance to quit) so its exe is not locked.
procedure StopFolderMenu(const Exe: String);
var
  Wnd: HWND;
  ResultCode, I: Integer;
begin
  Wnd := FindWindowByWindowName(SettingsTitle);
  if Wnd <> 0 then
    PostMessage(Wnd, WM_CLOSE, 0, 0);

  if FileExists(Exe) then
    Exec(Exe, '/quit', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);

  for I := 1 to 30 do
  begin
    if FindWindowByWindowName(SettingsTitle) = 0 then
      Break;
    Sleep(100);
  end;
  Sleep(300);  // let Windows release the file
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  ExtractTemporaryFile('FolderMenu.exe');
  StopFolderMenu(ExpandConstant('{tmp}\FolderMenu.exe'));
  Result := '';
end;

function InitializeUninstall(): Boolean;
begin
  StopFolderMenu(ExpandConstant('{app}\FolderMenu.exe'));
  Result := True;
end;

// Remove the start-at-sign-in entry, but only if it starts this installation.
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Cmd: String;
begin
  if CurUninstallStep = usPostUninstall then
    if RegQueryStringValue(HKEY_CURRENT_USER, RunKey, 'FolderMenu', Cmd) then
      if Pos(Lowercase(ExpandConstant('{app}\')), Lowercase(Cmd)) > 0 then
        RegDeleteValue(HKEY_CURRENT_USER, RunKey, 'FolderMenu');
end;
