#ifndef MyAppVersion
  #define MyAppVersion "1.0.8"
#endif
#ifndef Vst3SourceDir
  #define Vst3SourceDir "..\build\SDTune_artefacts\Release\VST3\SD-Tune.vst3"
#endif
#ifndef OutputDirPath
  #define OutputDirPath "..\dist"
#endif
#ifndef OutputFileBase
  #define OutputFileBase "SD-Tune-" + MyAppVersion + "-win64-setup"
#endif

#define MyAppName "SD-Tune"
#define MyAppPublisher "SD-Audio"
#define MyAppURL "https://github.com/SagyouDarui900/SD-Tune"

[Setup]
AppId=SD-Audio-{#MyAppName}
AppName={#MyAppName} (VST3)
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}/issues
DefaultDirName={commoncf64}\VST3\SD-Audio
DisableProgramGroupPage=yes
LicenseFile=..\LICENSE
OutputDir={#OutputDirPath}
OutputBaseFilename={#OutputFileBase}
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
UninstallFilesDir={commonappdata}\SD-Audio\Uninstall\{#MyAppName}
UninstallDisplayName={#MyAppName} VST3 ({#MyAppPublisher})

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "japanese"; MessagesFile: "compiler:Languages\Japanese.isl"

[InstallDelete]
; Remove legacy manual installation directly under Common Files\VST3
Type: filesandordirs; Name: "{commoncf64}\VST3\{#MyAppName}.vst3"

[Files]
Source: "{#Vst3SourceDir}\*"; DestDir: "{app}\{#MyAppName}.vst3"; Flags: ignoreversion recursesubdirs createallsubdirs
