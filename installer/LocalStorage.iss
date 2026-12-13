; LocalStorage installer (Inno Setup 6).
; Build it with installer\build.ps1: the script compiles the program, gathers the Qt files into
; build-installer\stage and passes StageDir here. The version comes from version.txt.

#define AppName "LocalStorage"
#define AppExe "LocalStorage.exe"
#define AppPublisher "Astor"

#ifndef AppVersion
  #define VerFile FileOpen(AddBackslash(SourcePath) + "..\version.txt")
  #define AppVersion Trim(FileRead(VerFile))
  #expr FileClose(VerFile)
#endif
#ifndef StageDir
  #define StageDir AddBackslash(SourcePath) + "..\build-installer\stage"
#endif

[Setup]
; AppId identifies the program for upgrades and uninstall: never change it.
AppId={{92A5B49D-CC62-451B-A988-A836953FB75F}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher={#AppPublisher}
AppCopyright=(c) 2026 {#AppPublisher}
VersionInfoVersion={#AppVersion}
VersionInfoProductVersion={#AppVersion}
VersionInfoDescription={#AppName} setup
; Per-user install by default (no administrator rights); the user may choose "for all users".
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
SetupIconFile=..\resources\LocalStorage.ico
UninstallDisplayIcon={app}\{#AppExe}
UninstallDisplayName={#AppName} {#AppVersion}
LicenseFile=..\LICENSE
OutputDir=..\dist
OutputBaseFilename={#AppName}-{#AppVersion}-setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
; Close a running copy (it lives in the tray) before replacing its files.
CloseApplications=yes
RestartApplications=no

[Languages]
Name: "uk"; MessagesFile: "compiler:Languages\Ukrainian.isl"
Name: "en"; MessagesFile: "compiler:Default.isl"

[CustomMessages]
uk.AutoStart=Запускати {#AppName} разом із Windows (згорнутою в трей)
en.AutoStart=Start {#AppName} with Windows (minimized to the tray)
uk.DataKept=Налаштування та історію запусків збережено:%n%1%nКопії на зовнішніх дисках не змінено.
en.DataKept=Settings and run history are kept in:%n%1%nCopies on external drives are not touched.

[Tasks]
Name: "autostart"; Description: "{cm:AutoStart}"
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "..\LICENSE"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion

[InstallDelete]
; Qt files of an older version that the new one no longer ships.
Type: filesandordirs; Name: "{app}\plugins"
Type: filesandordirs; Name: "{app}\platforms"
Type: filesandordirs; Name: "{app}\styles"
Type: filesandordirs; Name: "{app}\imageformats"
Type: filesandordirs; Name: "{app}\tls"
Type: filesandordirs; Name: "{app}\networkinformation"
Type: filesandordirs; Name: "{app}\generic"
Type: filesandordirs; Name: "{app}\iconengines"

[Icons]
Name: "{autoprograms}\{#AppName}"; Filename: "{app}\{#AppExe}"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\{#AppExe}"; Tasks: desktopicon

[Registry]
; The same value the program writes from Settings, so the checkbox there stays in step.
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "{#AppName}"; ValueData: """{app}\{#AppExe}"" --minimized"; Tasks: autostart; Flags: uninsdeletevalue
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueName: "{#AppName}"; Flags: uninsdeletevalue dontcreatekey

[Run]
Filename: "{app}\{#AppExe}"; Description: "{cm:LaunchProgram,{#AppName}}"; Flags: nowait postinstall skipifsilent

[Code]
// The data folder of the program: settings, check results, run history, log. Setup never
// moves or deletes it.
function DataDirs(): String;
var
  DataDir: String;
begin
  Result := '';
  // The program sets no organization name (main.cpp): its data folder is right in AppData.
  DataDir := ExpandConstant('{userappdata}\{#AppName}');
  if DirExists(DataDir) then
    Result := DataDir;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Dirs: String;
begin
  if (CurUninstallStep = usPostUninstall) and not UninstallSilent then begin
    Dirs := DataDirs();
    if Dirs <> '' then
      MsgBox(FmtMessage(CustomMessage('DataKept'), [Dirs]), mbInformation, MB_OK);
  end;
end;
