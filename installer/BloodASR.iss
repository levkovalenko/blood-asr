#ifndef AppVersion
  #error AppVersion is required
#endif
[Setup]
AppId=BloodASR
AppName=BloodASR
AppVersion={#AppVersion}
VersionInfoVersion={#AppVersion}.0
AppPublisher=BloodASR
AppPublisherURL=https://github.com/levkovalenko/blood-asr
DefaultDirName={localappdata}\Programs\BloodASR
DisableProgramGroupPage=yes
DisableWelcomePage=no
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
WizardStyle=modern
SetupIconFile=..\assets\BloodASR.ico
UninstallDisplayIcon={app}\BloodASR.exe
OutputDir=..\dist
OutputBaseFilename=BloodASR-Setup-{#AppVersion}-win-x64-unsigned
Compression=lzma2
SolidCompression=yes

[Languages]
Name: "ru"; MessagesFile: "compiler:Languages\Russian.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "..\out\bundle\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{userprograms}\BloodASR"; Filename: "{app}\BloodASR.exe"; WorkingDir: "{app}"
Name: "{userdesktop}\BloodASR"; Filename: "{app}\BloodASR.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\BloodASR.exe"; Description: "Запустить BloodASR"; Flags: nowait postinstall skipifsilent

[Code]
const
  RunPath = 'Software\Microsoft\Windows\CurrentVersion\Run';

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Current: String;
begin
  if CurUninstallStep = usUninstall then
    if RegQueryStringValue(HKCU, RunPath, 'OpenWhisprLite', Current) then
      if CompareText(Current, '"' + ExpandConstant('{app}\BloodASR.exe') + '" --background') = 0 then
        RegDeleteValue(HKCU, RunPath, 'OpenWhisprLite');
end;
