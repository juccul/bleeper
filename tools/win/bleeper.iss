; The Windows installer: for this user alone, without an administrator. Built with
;   iscc /DVersion=X.Y.Z /DTree=<folder made by `make windows`> bleeper.iss
; Bleeper runs it again for updates, silently and with /UPDATE. Each version has
; its own folder, and `current` is written once everything else is in place.
#ifndef Pack
  #define Pack "lzma2/ultra64"
#endif
#define Sdk "4.3.462"
#define SdkUrl "https://beeper-desktop.download.beeper.com/builds/Beeper%20x64%204.3.462.exe"
#define SdkSum "3f0039d6ee185f069332c61da660e347659210471ba6db15b3619e60c88058c7"
#define SdkFile "beeper_client_sdk_napi_binding.node"
#define SdkFileSum "e13a0ba55d709375dae920c6f3f5bea3d8ff1fb98b466aea23cf277d09d2bdf2"

[Setup]
AppId={{6E1B6C0C-6B1C-4B5E-9C55-8A1F0B1EE9E2}
AppName=Bleeper
AppVersion={#Version}
AppPublisher=juccul
AppPublisherURL=https://github.com/juccul/bleeper
VersionInfoVersion={#Version}
PrivilegesRequired=lowest
DefaultDirName={autopf}\Bleeper
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.18362
OutputBaseFilename=Bleeper-{#Version}-Setup
SetupIconFile=..\..\assets\bleeper.ico
UninstallDisplayIcon={app}\Bleeper.exe
UninstallDisplayName=Bleeper
WizardStyle=modern
Compression={#Pack}
SolidCompression=yes
SetupMutex=BleeperSetup
; The version that runs has its own files, so it may stay open.
CloseApplications=no
RestartApplications=no
ChangesAssociations=yes

[Files]
Source: "{#Tree}\*"; DestDir: "{app}\{#Version}"; Flags: recursesubdirs ignoreversion
Source: "{#Tree}\..\Bleeper.exe"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\Bleeper"; Filename: "{app}\Bleeper.exe"; AppUserModelID: "Bleeper"

[Registry]
Root: HKCU; Subkey: "Software\Classes\bleeper"; ValueType: string; ValueData: "URL:Bleeper"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Classes\bleeper"; ValueName: "URL Protocol"; ValueType: string; ValueData: ""
Root: HKCU; Subkey: "Software\Classes\bleeper\DefaultIcon"; ValueType: string; ValueData: "{app}\Bleeper.exe"
Root: HKCU; Subkey: "Software\Classes\bleeper\shell\open\command"; ValueType: string; ValueData: """{app}\Bleeper.exe"" ""%1"""
Root: HKCU; Subkey: "Software\Classes\AppUserModelId\Bleeper"; Flags: dontcreatekey uninsdeletekey
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueName: "Bleeper"; ValueType: none; Flags: dontcreatekey uninsdeletevalue

[Run]
Filename: "{app}\Bleeper.exe"; Description: "Open Bleeper"; Flags: postinstall nowait skipifsilent

[UninstallRun]
Filename: "{sys}\taskkill.exe"; Parameters: "/F /IM bleeper.exe /IM bleeper-engine.exe /IM bleeper-signin.exe"; Flags: runhidden; RunOnceId: "Close"

[UninstallDelete]
Type: filesandordirs; Name: "{app}"

[Code]
var
  Page: TDownloadWizardPage;

function OnProgress(const Url, FileName: String; const Progress, ProgressMax: Int64): Boolean;
begin
  Result := True;
end;

procedure InitializeWizard;
begin
  Page := CreateDownloadPage('Getting Beeper''s client library', 'Bleeper uses Beeper''s own library. It comes from Beeper directly.', @OnProgress);
end;

function SdkFolder: String;
begin
  Result := ExpandConstant('{app}\sdk\{#Sdk}');
end;

{ Beeper's installer carries the library in a 7-Zip archive, whole and in one piece. Windows' own tar reads those. }
function Unpack: Boolean;
var
  From, Into: TFileStream;
  Code: Integer;
  Inside, Found: String;
begin
  Result := False;
  Inside := 'resources/app.asar.unpacked/node_modules/@beeper/beeper-client-sdk/node/lib/napi-v8/{#SdkFile}';
  From := TFileStream.Create(ExpandConstant('{tmp}\beeper.exe'), fmOpenRead or fmShareDenyWrite);
  try
    Into := TFileStream.Create(ExpandConstant('{tmp}\beeper.7z'), fmCreate);
    try
      From.Seek(164547, soFromBeginning);
      Into.CopyFrom(From, 156638450, 1048576);
    finally
      Into.Free;
    end;
  finally
    From.Free;
  end;
  if not Exec(ExpandConstant('{sys}\tar.exe'), '-xf beeper.7z "' + Inside + '"', ExpandConstant('{tmp}'), SW_HIDE, ewWaitUntilTerminated, Code) or (Code <> 0) then Exit;
  Found := ExpandConstant('{tmp}\') + Inside;
  StringChangeEx(Found, '/', '\', True);
  if not FileExists(Found) or (GetSHA256OfFile(Found) <> '{#SdkFileSum}') then Exit;
  Result := ForceDirectories(SdkFolder) and CopyFile(Found, SdkFolder + '\{#SdkFile}.new', False)
    and (FileExists(SdkFolder + '\{#SdkFile}') or RenameFile(SdkFolder + '\{#SdkFile}.new', SdkFolder + '\{#SdkFile}'));
end;

function HasWebView: Boolean;
var
  V: String;
begin
  Result := (RegQueryStringValue(HKLM32, 'SOFTWARE\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}', 'pv', V)
    or RegQueryStringValue(HKCU, 'Software\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}', 'pv', V)) and (V <> '') and (V <> '0.0.0.0');
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Code: Integer;
  NeedSdk, NeedWeb: Boolean;
begin
  Result := '';
  NeedSdk := not FileExists(SdkFolder + '\{#SdkFile}');
  NeedWeb := not HasWebView;
  if not NeedSdk and not NeedWeb then Exit;
  Page.Clear;
  if NeedSdk then Page.Add('{#SdkUrl}', 'beeper.exe', '{#SdkSum}');
  { Microsoft's setup for the browser that sign-in windows use. Windows 11 has it. }
  if NeedWeb then Page.Add('https://go.microsoft.com/fwlink/p/?LinkId=2124703', 'webview.exe', '');
  Page.Show;
  try
    try
      Page.Download;
    except
      Result := 'Couldn''t download Beeper''s client library. Check your connection and try again.' + #13#10 + GetExceptionMessage;
      Exit;
    end;
    if NeedSdk and not Unpack then begin
      Result := 'Couldn''t unpack Beeper''s client library.';
      Exit;
    end;
    { Only the sign-in windows of a few networks need it, so Bleeper installs without it too. }
    if NeedWeb then Exec(ExpandConstant('{tmp}\webview.exe'), '/silent /install', '', SW_HIDE, ewWaitUntilTerminated, Code);
  finally
    Page.Hide;
  end;
end;

procedure CurStepChanged(Step: TSetupStep);
begin
  if Step = ssPostInstall then
    if not SaveStringToFile(ExpandConstant('{app}\current.new'), '{#Version}', False)
      or not (DeleteFile(ExpandConstant('{app}\current')) or not FileExists(ExpandConstant('{app}\current')))
      or not RenameFile(ExpandConstant('{app}\current.new'), ExpandConstant('{app}\current')) then
      RaiseException('Couldn''t finish the installation.');
end;
