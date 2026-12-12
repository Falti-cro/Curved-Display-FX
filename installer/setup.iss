#ifndef PluginVersion
  #define PluginVersion "0.3.10"
#endif

[Setup]
AppId={{A71C6D13-8B27-4F42-9C3A-7D8B61E4A205}
AppName=Curved FX
AppVersion={#PluginVersion}
AppPublisher=Falti-cro
DefaultDirName={autopf}\obs-studio
DisableDirPage=no
DefaultGroupName=Curved FX
UninstallDisplayIcon={app}\obs-plugins\64bit\obs-curved-fx.dll
OutputDir=..\installer-output
OutputBaseFilename=Curved-FX-Setup-v{#PluginVersion}
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64
ArchitecturesInstallIn64BitMode=x64
PrivilegesRequired=admin
DisableProgramGroupPage=yes
CloseApplications=yes
RestartApplications=no

[Files]
Source: "..\stage\obs-plugins\64bit\obs-curved-fx.dll"; DestDir: "{app}\obs-plugins\64bit"; Flags: ignoreversion

[Messages]
WelcomeLabel2=This will install Curved FX for OBS Studio.\n\nPlease close OBS Studio before continuing.
