#ifndef PluginVersion
  #define PluginVersion "0.1.0"
#endif

[Setup]
AppId={{B1E4F30A-9C67-4B7D-A2E1-5F3C8D6A9021}
AppName=Curved Display FX for OBS Studio
AppVersion={#PluginVersion}
AppPublisher=Falti-cro
DefaultDirName={code:GetOBSInstallPath}
DefaultGroupName=Curved Display FX
UninstallDisplayIcon={app}\obs-plugins\64bit\curved-display-fx.dll
OutputDir=..\installer-output
OutputBaseFilename=Curved-Display-FX-Setup-{#PluginVersion}
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64
ArchitecturesInstallIn64BitMode=x64
PrivilegesRequired=admin
DisableDirPage=no
DisableProgramGroupPage=yes
UsePreviousAppDir=no
CloseApplications=yes
RestartApplications=no

[Files]
Source: "..\stage\obs-plugins\64bit\curved-display-fx.dll"; DestDir: "{app}\obs-plugins\64bit"; Flags: ignoreversion

[Messages]
WelcomeLabel2=This will install Curved Display FX for OBS Studio.\n\nPlease close OBS Studio before continuing.

[Code]
function IsOBSInstallDir(Path: string): Boolean;
begin
  Result := FileExists(AddBackslash(Path) + 'bin\64bit\obs64.exe');
end;

function GetOBSInstallPath(Param: string): string;
var
  InstallPath: string;
begin
  Result := ExpandConstant('{autopf}\obs-studio');

  if RegQueryStringValue(HKLM64,
       'Software\Microsoft\Windows\CurrentVersion\Uninstall\OBS Studio_is1',
       'InstallLocation', InstallPath) and IsOBSInstallDir(InstallPath) then
    Result := InstallPath
  else if RegQueryStringValue(HKLM,
       'Software\Microsoft\Windows\CurrentVersion\Uninstall\OBS Studio_is1',
       'InstallLocation', InstallPath) and IsOBSInstallDir(InstallPath) then
    Result := InstallPath;
end;

function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := True;
  if CurPageID = wpSelectDir then
  begin
    if not IsOBSInstallDir(ExpandConstant('{app}')) then
    begin
      MsgBox(
        'The selected folder does not look like an OBS Studio installation.' + #13#10 + #13#10 +
        'Please select the OBS Studio root folder — the folder that contains the "bin" and "obs-plugins" folders.',
        mbError, MB_OK);
      Result := False;
    end;
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  InstalledDll: string;
begin
  if CurStep = ssPostInstall then
  begin
    InstalledDll := ExpandConstant('{app}\obs-plugins\64bit\curved-display-fx.dll');
    if not FileExists(InstalledDll) then
      RaiseException('Installation verification failed. Curved Display FX was not found at: ' + InstalledDll);
  end;
end;
