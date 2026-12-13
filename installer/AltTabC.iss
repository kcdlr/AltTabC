#ifndef MyAppVersion
  #error MyAppVersion must be supplied
#endif
#ifndef SourceDir
  #error SourceDir must be supplied
#endif
#ifndef OutputDir
  #error OutputDir must be supplied
#endif
#if VER < EncodeVer(7, 1, 1)
  #error Inno Setup 7.1.1 or newer is required
#endif

[Setup]
AppId={{C0A4B475-49FC-4E55-BBC5-4D62755D5F2C}
AppName=AltTabC
AppVersion={#MyAppVersion}
AppPublisher=kcdlr
AppPublisherURL=https://github.com/kcdlr/AltTabC
DefaultDirName={autopf}\AltTabC
DisableDirPage=yes
UsePreviousAppDir=no
DefaultGroupName=AltTabC
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#OutputDir}
OutputBaseFilename=AltTabC-v{#MyAppVersion}-windows-x64-setup
Compression=lzma2/ultra64
SolidCompression=yes
#ifdef SignRelease
SignTool=alttabc
SignedUninstaller=yes
#endif
WizardStyle=modern
CloseApplications=yes
RestartApplications=no
UninstallDisplayIcon={app}\AltTabC.exe
VersionInfoVersion={#MyAppVersion}.0
VersionInfoCompany=kcdlr
VersionInfoDescription=AltTabC インストーラー
VersionInfoCopyright=Copyright (c) 2026 kcdlr

[Languages]
Name: "japanese"; MessagesFile: "compiler:Languages\Japanese.isl"

[Files]
Source: "{#SourceDir}\AltTabC.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\THIRD-PARTY-NOTICES.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\third_party\powertoys\LICENSE"; DestDir: "{app}\third_party\powertoys"; Flags: ignoreversion

[Icons]
Name: "{group}\AltTabC"; Filename: "{app}\AltTabC.exe"; WorkingDir: "{app}"

[Registry]
Root: HKLM; Subkey: "Software\AltTabC"; ValueType: string; ValueName: "InstallPath"; ValueData: "{app}\AltTabC.exe"; Flags: uninsdeletekey
Root: HKLM; Subkey: "Software\AltTabC"; ValueType: string; ValueName: "Version"; ValueData: "{#MyAppVersion}"; Flags: uninsdeletekey

[Run]
Filename: "{app}\AltTabC.exe"; Description: "AltTabC を起動"; WorkingDir: "{app}"; Flags: nowait postinstall skipifsilent runasoriginaluser

[Code]
const
  AltTabCMutex = 'Local\AltTabC.SingleInstance.991d3cb4';
  ProcessQueryLimitedInformation = $1000;
  Synchronize = $100000;
  WMClose = $0010;

function GetWindowThreadProcessId(Wnd: HWND; var ProcessId: Cardinal): Cardinal;
  external 'GetWindowThreadProcessId@user32.dll stdcall';
function OpenProcess(DesiredAccess: Cardinal; InheritHandle: Boolean;
  ProcessId: Cardinal): THandle;
  external 'OpenProcess@kernel32.dll stdcall';
function QueryFullProcessImageName(Process: THandle; Flags: Cardinal;
  ImagePath: String; var PathLength: Cardinal): Boolean;
  external 'QueryFullProcessImageNameW@kernel32.dll stdcall';
function WaitForSingleObject(Handle: THandle; Milliseconds: Cardinal): Cardinal;
  external 'WaitForSingleObject@kernel32.dll stdcall';
function CloseHandle(Handle: THandle): Boolean;
  external 'CloseHandle@kernel32.dll stdcall';

function CloseInstalledInstance: Boolean;
var
  Wnd: HWND;
  ProcessId, PathLength: Cardinal;
  Process: THandle;
  ImagePath: String;
  WasRunning: Boolean;
begin
  WasRunning := CheckForMutexes(AltTabCMutex);
  CreateMutex(AltTabCMutex);
  Wnd := FindWindowByClassName('AltTabC.Controller');
  if Wnd = 0 then
  begin
    if WasRunning then
      Log('AltTabC mutex exists, but its controller window was not found.');
    Result := not WasRunning;
    Exit;
  end;

  ProcessId := 0;
  GetWindowThreadProcessId(Wnd, ProcessId);
  Process := OpenProcess(ProcessQueryLimitedInformation or Synchronize,
                         False, ProcessId);
  if Process = 0 then
  begin
    Log('Could not open the AltTabC controller process.');
    Result := False;
    Exit;
  end;

  try
    PathLength := 32768;
    SetLength(ImagePath, PathLength);
    Result := QueryFullProcessImageName(Process, 0, ImagePath, PathLength);
    if not Result then
    begin
      Log('Could not read the AltTabC controller process path.');
      Exit;
    end;
    SetLength(ImagePath, PathLength);
    Result := CompareText(ImagePath,
      ExpandConstant('{app}\AltTabC.exe')) = 0;
    if not Result then
    begin
      Log('The running AltTabC does not match the installed executable: ' + ImagePath);
      Exit;
    end;
    Result := PostMessage(Wnd, WMClose, 0, 0) and
      (WaitForSingleObject(Process, 10000) = 0);
    if not Result then
      Log('The installed AltTabC did not exit after WM_CLOSE.');
  finally
    CloseHandle(Process);
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  ResultCode: Integer;
begin
  if CurUninstallStep <> usUninstall then
    Exit;

  if not CloseInstalledInstance then
  begin
    SuppressibleMsgBox('AltTabC を終了できませんでした。アンインストールを中止します。',
                       mbError, MB_OK, IDOK);
    Abort;
  end;

  ResultCode := 0;
  if not Exec(ExpandConstant('{app}\AltTabC.exe'), '--startup-task remove-all',
              ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ResultCode) or
     (ResultCode <> 0) then
  begin
    SuppressibleMsgBox('サインイン時起動タスクを削除できませんでした。アンインストールを中止します。',
                       mbError, MB_OK, IDOK);
    Abort;
  end;
end;
