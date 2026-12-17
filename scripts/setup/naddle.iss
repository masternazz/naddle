; Naddle V3 setup (Inno Setup 6.5 or newer). Built by scripts\package-v3.ps1, which passes
;   /DAppVersion=0.4.0 /DVersionNumber=0.4.0.0 /DStageDir=<folder with the three programs> /DOutDir=<folder>
#ifndef AppVersion
  #error Build this with scripts\package-v3.ps1 (it passes AppVersion, VersionNumber, StageDir and OutDir).
#endif

[Setup]
; Not the key of the old zip install (NaddleV3); that one is removed while installing.
AppId={{4AB36758-95EC-4646-806E-63EECF417078}
AppName=Naddle V3
AppVersion={#AppVersion}
AppPublisher=masternazz
AppPublisherURL=https://github.com/masternazz/naddle
; The same folder the zip install used, so this upgrades it in place.
DefaultDirName={localappdata}\Programs\Naddle V3
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
OutputDir={#OutDir}
OutputBaseFilename=Naddle-Setup-{#AppVersion}
Compression=lzma2/ultra64
SolidCompression=yes
SetupIconFile=..\..\studio\src-tauri\icons\icon.ico
UninstallDisplayIcon={app}\naddle-studio.exe
UninstallDisplayName=Naddle V3
; The program closes the running Naddle itself (see [Code]); the recorder must finish writing first.
CloseApplications=no
RestartApplications=no
; The sign-in choice is read from the Run value, because the Settings page of the app can change it.
UsePreviousTasks=no
WizardStyle=modern dark
WizardBackColor=#131824
WizardImageBackColor=#131824
WizardSmallImageBackColor=#131824
WizardImageFile=wizard-side.png,wizard-side-2x.png
WizardSmallImageFile=wizard-small.png,wizard-small-2x.png
VersionInfoVersion={#VersionNumber}
VersionInfoProductVersion={#VersionNumber}
VersionInfoProductName=Naddle
VersionInfoCompany=masternazz
VersionInfoDescription=Naddle V3 setup
VersionInfoCopyright=masternazz

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Messages]
WelcomeLabel2=Naddle keeps the last minutes of your game and saves them when you press a hotkey. Your clips stay on your PC.%n%nIt installs for your account only.
WizardSelectTasks=Ready to install
SelectTasksDesc=Naddle V3 is ready to be installed.
SelectTasksLabel2=Choose what you want, then click Install.
FinishedHeadingLabel=Naddle V3 is installed
FinishedLabel=It is running. Start a game and it keeps the last minutes for you. Its ring next to the clock, or behind the small arrow there, opens it and shows what it is doing.
FinishedLabelNoIcons=It is running. Start a game and it keeps the last minutes for you. Its ring next to the clock, or behind the small arrow there, opens it and shows what it is doing.

[Tasks]
Name: "autostart"; Description: "Start Naddle when I sign in"
Name: "desktopicon"; Description: "Desktop shortcut"; Flags: unchecked
Name: "v2off"; Description: "Turn off the old Naddle V2 at sign-in"; Check: V2Active

[Files]
Source: "{#StageDir}\naddle-host.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\naddle-studio.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\naddle-doctor.exe"; DestDir: "{app}"; Flags: ignoreversion
; The add-on is not in the setup: installed only when the updater put it beside the setup.
Source: "{src}\naddle-voice.exe"; DestDir: "{app}"; Flags: external skipifsourcedoesntexist ignoreversion

; What the zip install left behind.
[InstallDelete]
Type: files; Name: "{app}\common.ps1"
Type: files; Name: "{app}\uninstall.ps1"
Type: files; Name: "{app}\VERSION"
Type: files; Name: "{app}\README.txt"

[UninstallDelete]
Type: files; Name: "{app}\naddle-voice.exe"

[Icons]
Name: "{autoprograms}\Naddle V3"; Filename: "{app}\naddle-studio.exe"; WorkingDir: "{app}"
Name: "{autodesktop}\Naddle V3"; Filename: "{app}\naddle-studio.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\naddle-host.exe"; WorkingDir: "{app}"; Flags: nowait
Filename: "{app}\naddle-studio.exe"; WorkingDir: "{app}"; Description: "Open Naddle"; Flags: nowait postinstall skipifsilent
; Studio's "Update now" passes /REOPEN with /SILENT: Naddle opens again when the update is done.
Filename: "{app}\naddle-studio.exe"; WorkingDir: "{app}"; Flags: nowait; Check: HasParam('/REOPEN')

[Code]
const
  RunKey = 'Software\Microsoft\Windows\CurrentVersion\Run';
  ApprovedKey = 'Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run';
  OldUninstallKey = 'Software\Microsoft\Windows\CurrentVersion\Uninstall\NaddleV3';
  WebView2Key = 'SOFTWARE\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}';
  RunName = 'Naddle V3';
  V2Name = 'Naddle Recorder';
  WM_CLOSE = 16;

function FindByClass(Parent, After: Longint; ClassName: String; Title: Longint): Longint;
  external 'FindWindowExW@user32.dll stdcall';
function FindByTitle(Parent, After: Longint; ClassName: Longint; Title: String): Longint;
  external 'FindWindowExW@user32.dll stdcall';
function GetWindowThreadProcessId(Wnd: Longint; var ProcessId: Cardinal): Cardinal;
  external 'GetWindowThreadProcessId@user32.dll stdcall';
function PostMessageW(Wnd: Longint; Msg: Cardinal; W, L: Longint): Boolean;
  external 'PostMessageW@user32.dll stdcall';
function OpenProcess(Access: Cardinal; Inherit: Boolean; ProcessId: Cardinal): THandle;
  external 'OpenProcess@kernel32.dll stdcall';
function WaitForSingleObject(Handle: THandle; Milliseconds: Cardinal): Cardinal;
  external 'WaitForSingleObject@kernel32.dll stdcall';
function TerminateProcess(Handle: THandle; ExitCode: Cardinal): Boolean;
  external 'TerminateProcess@kernel32.dll stdcall';
function CloseHandle(Handle: THandle): Boolean;
  external 'CloseHandle@kernel32.dll stdcall';
function GetCurrentProcess: THandle;
  external 'GetCurrentProcess@kernel32.dll stdcall';
function GetPackageFullName(Process: THandle; var Length: Cardinal; Name: Longint): Longint;
  external 'GetPackageFullName@kernel32.dll stdcall delayload';

var
  HadRun: Boolean;      { the Run value "Naddle V3" was there when Setup started }
  Upgrading: Boolean;   { Naddle V3 is already installed in the usual folder }
  TasksSet: Boolean;
  OurPids: array of Cardinal;

{ ---- Closing a running Naddle ---- }

function IsOurs(ProcessId: Cardinal): Boolean;
var
  I: Integer;
begin
  Result := False;
  for I := 0 to GetArrayLength(OurPids) - 1 do
    if OurPids[I] = ProcessId then Result := True;
end;

{ The programs running from the install folder. Copies started from anywhere else are left alone. }
procedure FindOurs;
var
  Locator, Service, Items, Item: Variant;
  I, N: Integer;
  Prefix, Path: String;
begin
  SetArrayLength(OurPids, 0);
  Prefix := Lowercase(AddBackslash(ExpandConstant('{app}')));
  try
    Locator := CreateOleObject('WbemScripting.SWbemLocator');
    Service := Locator.ConnectServer('.', 'root\cimv2');
    Items := Service.ExecQuery('SELECT ProcessId, ExecutablePath FROM Win32_Process ' +
      'WHERE Name = ''naddle-host.exe'' OR Name = ''naddle-studio.exe'' OR Name = ''naddle-doctor.exe'' OR Name = ''naddle-voice.exe''');
    for I := 0 to Items.Count - 1 do
    begin
      Item := Items.ItemIndex(I);
      if not VarIsNull(Item.ExecutablePath) then
      begin
        Path := Item.ExecutablePath;
        Path := Lowercase(Path);
        if Pos(Prefix, Path) = 1 then
        begin
          N := GetArrayLength(OurPids);
          SetArrayLength(OurPids, N + 1);
          OurPids[N] := Item.ProcessId;
        end;
      end;
    end;
  except
    { WMI does not answer: nothing is closed, and Windows reports a file in use if there is one. }
    SetArrayLength(OurPids, 0);
  end;
end;

procedure CloseWindowOf(Wnd: Longint);
var
  ProcessId: Cardinal;
begin
  GetWindowThreadProcessId(Wnd, ProcessId);
  if IsOurs(ProcessId) then PostMessageW(Wnd, WM_CLOSE, 0, 0);
end;

{ Asks the copy in the install folder to close, the way Stop-Naddle did: WM_CLOSE to the recorder's
  hidden window and to the Studio window. Each program gets 15 seconds to finish (the recorder
  saves what it is writing), then it is ended. }
procedure StopNaddle;
var
  Wnd: Longint;
  I: Integer;
  Process: THandle;
begin
  FindOurs;
  if GetArrayLength(OurPids) = 0 then Exit;
  Wnd := 0;
  repeat
    Wnd := FindByClass(0, Wnd, 'NaddleV3HostWindow', 0);
    if Wnd <> 0 then CloseWindowOf(Wnd);
  until Wnd = 0;
  Wnd := 0;
  repeat
    Wnd := FindByTitle(0, Wnd, 0, 'Naddle Studio');
    if Wnd <> 0 then CloseWindowOf(Wnd);
  until Wnd = 0;
  for I := 0 to GetArrayLength(OurPids) - 1 do
  begin
    Process := OpenProcess($100001, False, OurPids[I]);  { SYNCHRONIZE or PROCESS_TERMINATE }
    if Process <> 0 then
    begin
      if WaitForSingleObject(Process, 15000) <> 0 then
      begin
        TerminateProcess(Process, 1);
        WaitForSingleObject(Process, 5000);
      end;
      CloseHandle(Process);
    end;
  end;
  SetArrayLength(OurPids, 0);
end;

{ ---- Start at sign-in, and V2 ---- }

function V2Backup: String;
begin
  Result := ExpandConstant('{localappdata}\Naddle\v3\v2-autostart.txt');
end;

{ V2's Run value is there and Windows has not switched it off (an odd first byte is "off"). }
function V2Active: Boolean;
var
  Value: String;
  Switch: AnsiString;
begin
  Result := RegQueryStringValue(HKCU, RunKey, V2Name, Value) and (Value <> '');
  if Result and RegQueryBinaryValue(HKCU, ApprovedKey, V2Name, Switch) and (Length(Switch) > 0) then
    Result := (Ord(Switch[1]) and 1) = 0;
end;

function HasParam(Name: String): Boolean;
var
  I: Integer;
begin
  Result := False;
  for I := 1 to ParamCount do
    if Pos(Lowercase(Name), Lowercase(ParamStr(I))) = 1 then Result := True;
end;

{ The tick box, except for a silent upgrade without /TASKS=: that keeps what the person had. }
function WantAutostart: Boolean;
begin
  if Upgrading and WizardSilent and not HasParam('/TASKS=') then
    Result := HadRun
  else
    Result := WizardIsTaskSelected('autostart');
end;

procedure TurnOffV2;
var
  Value: String;
  Lines: TArrayOfString;
begin
  if RegQueryStringValue(HKCU, RunKey, V2Name, Value) then
  begin
    SetArrayLength(Lines, 1);
    Lines[0] := Value;
    ForceDirectories(ExtractFilePath(V2Backup));
    if SaveStringsToUTF8File(V2Backup, Lines, False) then
      RegDeleteValue(HKCU, RunKey, V2Name);  { only once it can be put back }
  end;
end;

procedure RestoreV2;
var
  Lines: TArrayOfString;
begin
  if FileExists(V2Backup) then
  begin
    if LoadStringsFromFile(V2Backup, Lines) and (GetArrayLength(Lines) > 0) and (Trim(Lines[0]) <> '') then
    begin
      RegWriteStringValue(HKCU, RunKey, V2Name, Trim(Lines[0]));
      DeleteFile(V2Backup);
    end;
  end;
end;

{ ---- Setup ---- }

{ Apps from the Store (MSIX packages) keep what they and their child programs write
  to the registry to themselves, so Windows would never start Naddle at sign-in. Such a program has a
  package identity, and child programs may inherit it. If the question cannot be asked, go on. }
function StartedFromPackagedApp: Boolean;
var
  Size: Cardinal;
begin
  Result := False;
  try
    Size := 0;
    Result := GetPackageFullName(GetCurrentProcess, Size, 0) = 122;  { ERROR_INSUFFICIENT_BUFFER }
  except
  end;
end;

function InitializeSetup: Boolean;
begin
  Result := True;
  if StartedFromPackagedApp then
  begin
    MsgBox('This setup was started from an app that keeps its changes to itself, so Windows would ' +
      'not start Naddle at sign-in. Nothing was installed. Close that app, open the folder in ' +
      'File Explorer and double-click the setup there.', mbError, MB_OK);
    Result := False;
    Exit;
  end;
  HadRun := RegValueExists(HKCU, RunKey, RunName);
  Upgrading := FileExists(ExpandConstant('{localappdata}\Programs\Naddle V3\naddle-host.exe'));
end;

function WebView2Missing: Boolean;
var
  Version: String;
begin
  Result := True;
  if RegQueryStringValue(HKLM32, WebView2Key, 'pv', Version) and (Version <> '') and (Version <> '0.0.0.0') then
    Result := False
  else if RegQueryStringValue(HKCU, WebView2Key, 'pv', Version) and (Version <> '') and (Version <> '0.0.0.0') then
    Result := False;
end;

{ On an upgrade the sign-in box starts as the person left it (the app's Settings page can change it).
  A silent setup comes through here too; there WantAutostart decides. }
procedure CurPageChanged(CurPageID: Integer);
begin
  if CurPageID = wpSelectTasks then
    WizardForm.NextButton.Caption := SetupMessage(msgButtonInstall);
  if (CurPageID = wpSelectTasks) and Upgrading and not WizardSilent and not TasksSet then
  begin
    TasksSet := True;
    WizardForm.TasksList.Checked[0] := HadRun;
  end;
  if (CurPageID = wpFinished) and WebView2Missing then
  begin
    WizardForm.FinishedLabel.Caption := WizardForm.FinishedLabel.Caption + #13#10#13#10 +
      'The Naddle window needs Microsoft WebView2, which this PC does not have yet: get it at ' +
      'developer.microsoft.com/microsoft-edge/webview2.';
    WizardForm.FinishedLabel.AdjustHeight;
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  StopNaddle;
  Result := '';
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then
  begin
    RegDeleteKeyIncludingSubkeys(HKCU, OldUninstallKey);
    if WantAutostart then
    begin
      RegWriteStringValue(HKCU, RunKey, RunName, '"' + ExpandConstant('{app}\naddle-host.exe') + '"');
      { A first install turns the Windows switch on too, as the app's Settings page does. An upgrade
        leaves it, so a "off" set in Task Manager stays off. }
      if not HadRun then
        RegWriteBinaryValue(HKCU, ApprovedKey, RunName, #2#0#0#0#0#0#0#0#0#0#0#0);
    end
    else
      RegDeleteValue(HKCU, RunKey, RunName);
    if WizardIsTaskSelected('v2off') then TurnOffV2;
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usUninstall then
  begin
    StopNaddle;
    RegDeleteValue(HKCU, RunKey, RunName);
    RegDeleteValue(HKCU, ApprovedKey, RunName);
    RestoreV2;
  end;
end;
