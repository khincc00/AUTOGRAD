; Inno Setup script: installs Reference Color Match into OBS Studio's system plugin folder.
; Build with ISCC.exe from the repository root of obs-reference-color.

#define AppName "Reference Color Match"
#define AppVersion "1.0.0"

[Setup]
AppId={{06268879-D9A0-4BB8-B089-F137D86CF4B7}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher=Reference Color Match
; OBS loads plugins from %ProgramData%\obs-studio\plugins\<plugin>\bin\64bit and \data.
DefaultDirName={commonappdata}\obs-studio\plugins\obs-reference-color
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=..\dist
OutputBaseFilename=ReferenceColorMatch-Setup-win64
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
UninstallDisplayName={#AppName} (OBS filter)
InfoAfterFile=AFTER-INSTALL.txt

[Files]
Source: "..\build\stage\obs-reference-color\bin\64bit\obs-reference-color.dll"; DestDir: "{app}\bin\64bit"; Flags: ignoreversion
Source: "..\build\stage\obs-reference-color\data\reference_color.effect"; DestDir: "{app}\data"; Flags: ignoreversion
