#ifndef PluginVersion
  #define PluginVersion "0.1.0"
#endif
[Setup]
AppId={{B1E4F30A-9C67-4B7D-A2E1-5F3C8D6A9021}
AppName=Curved Display FX for OBS Studio
AppVersion={#PluginVersion}
AppPublisher=Falti-cro
DefaultDirName={autopf}\obs-studio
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
DisableProgramGroupPage=yes
CloseApplications=yes
RestartApplications=no
[Files]
Source: "..\stage\obs-plugins\64bit\curved-display-fx.dll"; DestDir: "{app}\obs-plugins\64bit"; Flags: ignoreversion
[Messages]
WelcomeLabel2=This will install Curved Display FX for OBS Studio.\n\nPlease close OBS Studio before continuing.
