#ifndef PluginVersion
  #define PluginVersion "0.3.15"
#endif

[Setup]
AppId={{A71C6D13-8B27-4F42-9C3A-7D8B61E4A205}
AppName=3D Perspective FX
AppVersion={#PluginVersion}
AppPublisher=Falti-cro
DefaultDirName={autopf}\obs-studio
DisableDirPage=no
DefaultGroupName=3D Perspective FX
UninstallDisplayIcon={app}\obs-plugins\64bit\obs-3D-perspective-fx.dll
OutputDir=..\installer-output
OutputBaseFilename=3D-Perspective-FX-v{#PluginVersion}
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64
ArchitecturesInstallIn64BitMode=x64
PrivilegesRequired=admin
DisableProgramGroupPage=yes
CloseApplications=yes
RestartApplications=no

[InstallDelete]
Type: files; Name: "{app}\\obs-plugins\\64bit\\obs-curved-fx.dll"

[Files]
Source: "..\stage\obs-plugins\64bit\obs-3D-perspective-fx.dll"; DestDir: "{app}\obs-plugins\64bit"; Flags: ignoreversion

[Messages]
WelcomeLabel2=This will install 3D Perspective FX for OBS Studio.\n\nPlease close OBS Studio before continuing.
