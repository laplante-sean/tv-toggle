; Installer for TV Toggle. Built by build.ps1 -Installer; needs Inno Setup 6.6 or later.
; Installs for the current user only, so it never asks for administrator permission.
#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif

[Setup]
; Identifies the app to Windows. Changing it would break updates of existing installs.
AppId={{7E0C3C5B-58C4-4C0D-9B0E-6E4D0F6A2C71}
AppName=TV Toggle
AppVersion={#AppVersion}
AppVerName=TV Toggle {#AppVersion}
AppPublisher=TV Toggle
VersionInfoVersion={#AppVersion}
PrivilegesRequired=lowest
DefaultDirName={localappdata}\Programs\TV Toggle
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
MinVersion=10.0.22000
CloseApplications=no
WizardStyle=modern dynamic
SetupIconFile=..\assets\TvToggle.ico
UninstallDisplayIcon={app}\TvToggle.exe
UninstallDisplayName=TV Toggle
OutputDir=..\dist
OutputBaseFilename=TvToggle-Setup-{#AppVersion}
Compression=lzma2/max
SolidCompression=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; Flags: unchecked

[InstallDelete]
Type: files; Name: "{app}\*.old"

[Files]
Source: "..\dist\TvToggle.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\dist\TvToggleMenu.dll"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{userprograms}\TV Toggle"; Filename: "{app}\TvToggle.exe"
Name: "{userdesktop}\TV Toggle"; Filename: "{app}\TvToggle.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\TvToggle.exe"; Parameters: "--background"; Flags: nowait; Check: HelperWasRunning
Filename: "{app}\TvToggle.exe"; Description: "{cm:LaunchProgram,TV Toggle}"; Flags: nowait postinstall skipifsilent

[UninstallRun]
; Removes the right-click entry, its certificate and the sign-in helper.
Filename: "{app}\TvToggle.exe"; Parameters: "--uninstall"; RunOnceId: "Cleanup"

[UninstallDelete]
Type: files; Name: "{app}\TvToggle.ini"
Type: files; Name: "{app}\*.old"

[Code]
var
  RestartHelper: Boolean;

function HelperWasRunning: Boolean;
begin
  Result := RestartHelper;
end;

// Windows may still have the menu DLL loaded. A file in use can't be replaced, but it can be renamed.
procedure MoveAsideIfLocked(const FileName: String);
var
  Stream: TFileStream;
begin
  if not FileExists(FileName) then Exit;
  try
    Stream := TFileStream.Create(FileName, fmOpenReadWrite or fmShareExclusive);
    Stream.Free;
  except
    RenameFile(FileName, FileName + '.' + GetDateTimeString('yyyymmddhhnnss', #0, #0) + '.old');
  end;
end;

// When updating, close the running copy first and remember to start its helper again.
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Code: Integer;
begin
  Result := '';
  if not FileExists(ExpandConstant('{app}\TvToggle.exe')) then Exit;
  RestartHelper := FindWindowByClassName('TvToggle.Helper') <> 0;
  Exec(ExpandConstant('{app}\TvToggle.exe'), '--quit', '', SW_HIDE, ewWaitUntilTerminated, Code);
  MoveAsideIfLocked(ExpandConstant('{app}\TvToggle.exe'));
  MoveAsideIfLocked(ExpandConstant('{app}\TvToggleMenu.dll'));
end;
